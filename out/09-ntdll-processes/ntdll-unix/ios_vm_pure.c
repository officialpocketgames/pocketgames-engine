// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 10: pure parts of memory on iOS (see ios_vm_pure.h).

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ios_vm_pure.h"

static uint64_t round_up( uint64_t v, uint64_t align )
{
    return (v + align - 1) & ~(align - 1);
}

/* ---------- Part A2 ---------- */

uint64_t ios_vm_user_limit( uint64_t task_max_address, uint64_t windows_limit )
{
    uint64_t limit = task_max_address & ~(IOS_GRANULARITY - 1);

    if (!limit || limit > windows_limit) limit = windows_limit;
    return limit;
}

/* ---------- spec 09 round 6 ---------- */

uint64_t ios_vm_reported_highest( uint64_t user_limit )
{
    return user_limit - 1;
}

int ios_big_reserve_due( uint32_t type, uint64_t size )
{
    return (type & 0x2000 /* MEM_RESERVE */) && size >= IOS_BIG_RESERVE_SIZE;
}

char *ios_big_reserve_line( char *buf, size_t len, uint64_t size, uint64_t asked, uint32_t type,
                            uint32_t status, uint64_t result, unsigned int process, int placed )
{
    const char *where = "";
    char at[24];

    if (!len) return buf;
    if (asked) snprintf( at, sizeof(at), "%#llx", (unsigned long long)asked );
    else snprintf( at, sizeof(at), "any" );
    if (!status && placed == IOS_PLACED_HOST) where = ", host range";
    else if (!status && placed == IOS_PLACED_IOS) where = ", iOS placed";
    snprintf( buf, len, "[vm] reserve %#llx at %s (type %#x): %#x -> %#llx (process %u%s)",
              (unsigned long long)size, at, (unsigned int)type, (unsigned int)status,
              status ? 0ull : (unsigned long long)result, process, where );
    return buf;
}

/* ---------- spec 09 round 6 item 15 ---------- */

static uint64_t range_size( const struct ios_vm_range *r )
{
    return r->end - r->start;
}

/* list keeps the IOS_VM_SCAN_MAX largest ranges: a new one replaces the smallest when full */
static void keep_largest( struct ios_vm_range *list, unsigned int *count, const struct ios_vm_range *r )
{
    unsigned int i, smallest = 0;

    if (*count < IOS_VM_SCAN_MAX)
    {
        list[(*count)++] = *r;
        return;
    }
    for (i = 1; i < *count; i++)
        if (range_size( &list[i] ) < range_size( &list[smallest] )) smallest = i;
    if (range_size( r ) > range_size( &list[smallest] )) list[smallest] = *r;
}

int ios_vm_scan( uint64_t lo, uint64_t hi, uint64_t min_free, uint64_t min_used,
                 ios_vm_region_fn region, void *ctx, struct ios_vm_scan *scan )
{
    struct ios_vm_range run;
    uint64_t cursor = lo;
    int have_run = 0, ret = 0;

    memset( scan, 0, sizeof(*scan) );
    memset( &run, 0, sizeof(run) );
    while (cursor < hi)
    {
        uint64_t addr = cursor, size = 0, start, end;
        int prot = 0;

        scan->queries++;
        if (region( ctx, &addr, &size, &prot ) || !size || addr >= hi)
        {
            addr = hi;   /* nothing mapped from cursor up to hi */
            size = 0;
        }
        else if (addr + size < addr || addr + size <= cursor)
        {
            ret = -1;    /* a region below the cursor: no progress, stop */
            break;
        }
        start = addr < cursor ? cursor : addr;
        if (start > cursor)
        {
            struct ios_vm_range hole;

            memset( &hole, 0, sizeof(hole) );
            hole.start = cursor;
            hole.end = start;
            hole.tag = hole.share = -1;
            scan->free_total += start - cursor;
            if (start - cursor >= min_free) keep_largest( scan->free, &scan->free_count, &hole );
            if (have_run && range_size( &run ) >= min_used) keep_largest( scan->used, &scan->used_count, &run );
            have_run = 0;
        }
        if (!size) break;
        end = (addr + size > hi) ? hi : addr + size;
        if (have_run && run.end == start)
        {
            run.end = end;
            run.regions++;
        }
        else
        {
            if (have_run && range_size( &run ) >= min_used) keep_largest( scan->used, &scan->used_count, &run );
            run.start = start;
            run.end = end;
            run.prot = prot;
            run.tag = run.share = -1;
            run.regions = 1;
            have_run = 1;
        }
        cursor = end;
    }
    if (have_run && range_size( &run ) >= min_used) keep_largest( scan->used, &scan->used_count, &run );
    return ret;
}

int ios_vm_pick_range( const struct ios_vm_range *ranges, unsigned int count, uint64_t size,
                       uint64_t align_mask, uint64_t floor, uint64_t ceiling, uint64_t skip,
                       uint64_t *addr )
{
    uint64_t best_len = 0, best_start = 0, best_addr = 0;
    unsigned int i;
    int best = -1;

    if (!size) return -1;
    for (i = 0; i < count; i++)
    {
        uint64_t start = ranges[i].start, end = ranges[i].end, a;

        if (i < 64 && (skip >> i) & 1) continue;
        if (start < floor) start = floor;
        if (end > ceiling) end = ceiling;
        if (end <= start || end - start < size) continue;
        a = (end - size) & ~align_mask;
        if (a < start) continue;
        if (best < 0 || end - start > best_len || (end - start == best_len && start < best_start))
        {
            best = (int)i;
            best_len = end - start;
            best_start = start;
            best_addr = a;
        }
    }
    if (best >= 0) *addr = best_addr;
    return best;
}

int ios_vm_place( uint64_t size, uint64_t align_mask, uint64_t floor, uint64_t ceiling,
                  ios_vm_scan_fn scan, ios_vm_try_fn try_map, void *ctx, uint64_t *addr,
                  unsigned int *tries )
{
    struct ios_vm_scan map;
    unsigned int walks;

    *tries = 0;
    for (walks = 0; walks <= IOS_HOST_RANGE_REWALKS; walks++)
    {
        uint64_t skip = 0, a;
        int i, taken = 0;

        if (scan( ctx, size, &map )) return -1;
        while (!taken && (i = ios_vm_pick_range( map.free, map.free_count, size, align_mask, floor,
                                                 ceiling, skip, &a )) >= 0)
        {
            (*tries)++;
            switch (try_map( ctx, a, size ))
            {
            case IOS_TRY_OK:
                *addr = a;
                return 0;
            case IOS_TRY_TAKEN:
                taken = 1;   /* the map changed: walk it again */
                break;
            default:
                skip |= 1ull << i;
                break;
            }
        }
        if (!taken) return -1;
    }
    return -1;
}

int ios_vm_host_range_wanted( int wow, uint64_t size )
{
    return !wow && size >= IOS_HOST_RANGE_MIN;
}

uint64_t ios_vm_host_floor( int probe, uint64_t space_start )
{
    if (probe == IOS_PROBE_OK || space_start >= IOS_VM_BAND_START) return space_start;
    return IOS_VM_BAND_START;
}

const char *ios_kr_name( int kr )
{
    /* the values of <mach/kern_return.h> (virtual.c checks them against the SDK's names) */
    switch (kr)
    {
    case 0: return "KERN_SUCCESS";
    case 1: return "KERN_INVALID_ADDRESS";
    case 2: return "KERN_PROTECTION_FAILURE";
    case 3: return "KERN_NO_SPACE";
    case 4: return "KERN_INVALID_ARGUMENT";
    case 5: return "KERN_FAILURE";
    case 6: return "KERN_RESOURCE_SHORTAGE";
    case 8: return "KERN_NO_ACCESS";
    default: return NULL;
    }
}

static void append( char *buf, size_t len, size_t *pos, const char *fmt, ... )
    __attribute__((format(printf, 4, 5)));

static void append( char *buf, size_t len, size_t *pos, const char *fmt, ... )
{
    va_list args;
    int n;

    if (*pos + 1 >= len) return;
    va_start( args, fmt );
    n = vsnprintf( buf + *pos, len - *pos, fmt, args );
    va_end( args );
    if (n < 0) return;
    *pos = (*pos + (size_t)n >= len) ? len - 1 : *pos + (size_t)n;
}

/* bytes as GB to a tenth: "<whole>.<tenth>" */
static void gb( uint64_t bytes, unsigned long long *whole, unsigned int *tenth )
{
    uint64_t tenths = (bytes / 0x100000 * 10 + 512) / 1024;   /* MB first: no overflow */

    *whole = tenths / 10;
    *tenth = (unsigned int)(tenths % 10);
}

/* indexes of ranges[0..count) by size, largest first (ties: the lower first) */
static unsigned int by_size( const struct ios_vm_range *ranges, unsigned int count, unsigned int *idx )
{
    unsigned int i, j;

    for (i = 0; i < count; i++)
    {
        unsigned int k = i;

        for (j = i; j > 0; j--)
        {
            const struct ios_vm_range *a = &ranges[idx[j - 1]], *b = &ranges[k];

            if (range_size( a ) > range_size( b ) ||
                (range_size( a ) == range_size( b ) && a->start < b->start)) break;
            idx[j] = idx[j - 1];
        }
        idx[j] = k;
    }
    return count;
}

char *ios_format_host_map( char *buf, size_t len, const struct ios_vm_scan *scan,
                           unsigned int max_free, unsigned int max_used )
{
    unsigned int idx[IOS_VM_SCAN_MAX], i, n;
    unsigned long long whole;
    unsigned int tenth;
    size_t pos = 0;

    if (!len) return buf;
    buf[0] = 0;
    if (max_free)
    {
        n = by_size( scan->free, scan->free_count, idx );
        if (n > max_free) n = max_free;
        append( buf, len, &pos, "free" );
        if (!n) append( buf, len, &pos, " none" );
        for (i = 0; i < n; i++)
        {
            const struct ios_vm_range *r = &scan->free[idx[i]];

            gb( range_size( r ), &whole, &tenth );
            append( buf, len, &pos, "%s %#llx-%#llx (%llu.%u GB)", i ? "," : "",
                    (unsigned long long)r->start, (unsigned long long)r->end, whole, tenth );
        }
        append( buf, len, &pos, "; " );
    }
    if (max_used)
    {
        n = by_size( scan->used, scan->used_count, idx );
        if (n > max_used) n = max_used;
        append( buf, len, &pos, "mapped" );
        if (!n) append( buf, len, &pos, " none" );
        for (i = 0; i < n; i++)
        {
            const struct ios_vm_range *r = &scan->used[idx[i]];
            char tag[16] = "?", share[16] = "";

            if (r->tag >= 0) snprintf( tag, sizeof(tag), "%d", r->tag );
            if (r->share >= 0) snprintf( share, sizeof(share), " sm %d", r->share );
            gb( range_size( r ), &whole, &tenth );
            append( buf, len, &pos, "%s %#llx-%#llx prot %d tag %s%s (%llu.%u GB, %u region%s)",
                    i ? "," : "", (unsigned long long)r->start, (unsigned long long)r->end, r->prot,
                    tag, share, whole, tenth, r->regions, r->regions == 1 ? "" : "s" );
        }
        append( buf, len, &pos, "; " );
    }
    gb( scan->free_total, &whole, &tenth );
    append( buf, len, &pos, "%llu.%u GB free in all", whole, tenth );
    return buf;
}

char *ios_format_probe( char *buf, size_t len, int probe, uint64_t addr, int kr )
{
    const char *name = ios_kr_name( kr );
    char krbuf[24];
    size_t pos = 0;

    if (!len) return buf;
    buf[0] = 0;
    if (!name)
    {
        snprintf( krbuf, sizeof(krbuf), "kr %d", kr );
        name = krbuf;
    }
    append( buf, len, &pos, "probe below %#llx: ", (unsigned long long)IOS_VM_BAND_START );
    switch (probe)
    {
    case IOS_PROBE_OK:
        append( buf, len, &pos, "%#llx 1 GB -> %s (released)", (unsigned long long)addr, name );
        break;
    case IOS_PROBE_REFUSED:
        append( buf, len, &pos, "%#llx 1 GB -> %s; ranges below unused", (unsigned long long)addr, name );
        break;
    case IOS_PROBE_NO_RANGE:
        append( buf, len, &pos, "no free 1 GB range; ranges below unused" );
        break;
    default:
        append( buf, len, &pos, "no host map; ranges below unused" );
        break;
    }
    return buf;
}

/* ---------- spec 09 item 16 ---------- */

static uint32_t pe_read32( const unsigned char *p );                 /* below, with ios_pe_find_export */
static int pe_range_ok( size_t size, uint64_t off, uint64_t len );

void ios_vm_space_figures( uint64_t boot_free, uint64_t now_free, uint64_t *total, uint64_t *avail )
{
    *avail = now_free;
    *total = boot_free > now_free ? boot_free : now_free;
}

int ios_vm_cache_fresh( uint64_t now, uint64_t at, uint64_t max_age )
{
    return at && now >= at && now - at < max_age;
}

int ios_query_log_due( struct ios_query_log *log, int kind, uint64_t caller )
{
    unsigned int i;

    if (kind < 0 || kind >= IOS_QUERY_KINDS || log->lines >= IOS_QUERY_LINES) return 0;
    for (i = 0; i < log->count[kind]; i++) if (log->callers[kind][i] == caller) return 0;
    if (log->count[kind] >= IOS_QUERY_PER_KIND) return 0;
    log->callers[kind][log->count[kind]++] = caller;
    log->lines++;
    return 1;
}

char *ios_query_line( char *buf, size_t len, unsigned int process, int kind, const uint64_t *values,
                      const char *caller )
{
    static const char * const names[IOS_QUERY_KINDS] =
    {
        "SystemBasicInformation", "SystemEmulationBasicInformation", "SystemPerformanceInformation",
        "ProcessVmCounters", "address space (private class)"
    };
    unsigned long long whole, whole2;
    unsigned int tenth, tenth2;
    size_t pos = 0;

    if (!len) return buf;
    buf[0] = 0;
    if (kind < 0 || kind >= IOS_QUERY_KINDS) return buf;
    append( buf, len, &pos, "[vm] process %u query %s: ", process, names[kind] );
    switch (kind)
    {
    case IOS_QUERY_BASIC:
    case IOS_QUERY_EMULATION_BASIC:
        append( buf, len, &pos, "lowest %#llx, highest %#llx, physical %llu MB", (unsigned long long)values[0],
                (unsigned long long)values[1], (unsigned long long)(values[2] >> 20) );
        break;
    case IOS_QUERY_PERFORMANCE:
        append( buf, len, &pos, "available %llu MB, commit limit %llu MB, committed %llu MB",
                (unsigned long long)(values[0] >> 20), (unsigned long long)(values[1] >> 20),
                (unsigned long long)(values[2] >> 20) );
        break;
    case IOS_QUERY_VM_COUNTERS:
        append( buf, len, &pos, "working set %llu MB, virtual size %llu MB", (unsigned long long)(values[0] >> 20),
                (unsigned long long)(values[1] >> 20) );
        break;
    default:
        gb( values[0], &whole, &tenth );
        gb( values[1], &whole2, &tenth2 );
        append( buf, len, &pos, "total %llu.%u GB, available %llu.%u GB", whole, tenth, whole2, tenth2 );
        break;
    }
    append( buf, len, &pos, " from %s", caller ? caller : "?" );
    return buf;
}

/* ---------- spec 09 item 17 ---------- */

int ios_steer_enabled( const char *value )
{
    /* off by default since test build 116 (spec 09 item 17): only PG_VM_STEER=1 turns it on */
    return value && !strcmp( value, "1" );
}

int ios_steer_refuse( const struct ios_steer *steer, int enabled, int eligible, uint64_t size,
                      uint64_t free_bytes )
{
    if (!enabled || !eligible || size < IOS_STEER_MIN) return 0;
    if (!steer->expect || size != steer->expect) return 0;
    return size > free_bytes / 2;
}

void ios_steer_note( struct ios_steer *steer, int eligible, int reserve, uint64_t size, uint32_t status )
{
    if (!reserve) return;   /* a commit, a reset...: not a reservation, the chain stays */
    if (eligible && status == IOS_STATUS_NO_MEMORY && size >= IOS_STEER_MIN) steer->expect = size / 2;
    else steer->expect = 0;
}

char *ios_steer_line( char *buf, size_t len, uint64_t size, uint64_t free_bytes, uint64_t largest )
{
    unsigned long long free_gb, largest_gb;
    unsigned int free_tenth, largest_tenth;

    if (!len) return buf;
    gb( free_bytes, &free_gb, &free_tenth );
    gb( largest, &largest_gb, &largest_tenth );
    snprintf( buf, len, "[vm] reserve %#llx refused so the program retries smaller (free %llu.%u GB, largest "
              "%llu.%u GB)", (unsigned long long)size, free_gb, free_tenth, largest_gb, largest_tenth );
    return buf;
}

/* the export directory of a mapped PE image: 1 with its RVA and size */
static int pe_exports( const unsigned char *base, size_t size, uint32_t *exp_rva, uint32_t *exp_size )
{
    uint32_t nt_off, magic_off, dir_off;

    if (!base || !pe_range_ok( size, 0, 0x40 ) || base[0] != 'M' || base[1] != 'Z') return 0;
    nt_off = pe_read32( base + 0x3c );
    if (!pe_range_ok( size, nt_off, 24 + 2 )) return 0;
    if (base[nt_off] != 'P' || base[nt_off + 1] != 'E' || base[nt_off + 2] || base[nt_off + 3]) return 0;
    magic_off = nt_off + 24;
    switch (base[magic_off] | (base[magic_off + 1] << 8))
    {
    case 0x20b: dir_off = magic_off + 112; break;  /* PE32+ */
    case 0x10b: dir_off = magic_off + 96; break;   /* PE32 */
    default: return 0;
    }
    if (!pe_range_ok( size, dir_off, 8 )) return 0;
    *exp_rva = pe_read32( base + dir_off );
    *exp_size = pe_read32( base + dir_off + 4 );
    return *exp_rva && *exp_size >= 40 && pe_range_ok( size, *exp_rva, *exp_size );
}

int ios_pe_nearest_export( const void *image, size_t size, uint32_t rva, char *name, size_t len,
                           uint32_t *offset )
{
    const unsigned char *base = image, *exports;
    uint32_t exp_rva, exp_size, count, funcs, names, ords, nfuncs, i, best_rva = 0, best_name = 0;
    int found = 0;

    if (!len || !pe_exports( base, size, &exp_rva, &exp_size )) return 0;
    exports = base + exp_rva;
    nfuncs = pe_read32( exports + 20 );  /* NumberOfFunctions */
    count = pe_read32( exports + 24 );   /* NumberOfNames */
    funcs = pe_read32( exports + 28 );
    names = pe_read32( exports + 32 );
    ords = pe_read32( exports + 36 );
    if (!pe_range_ok( size, names, (uint64_t)count * 4 ) || !pe_range_ok( size, ords, (uint64_t)count * 2 ) ||
        !pe_range_ok( size, funcs, (uint64_t)nfuncs * 4 ))
        return 0;
    for (i = 0; i < count; i++)
    {
        unsigned int ordinal = base[ords + 2 * (size_t)i] | (base[ords + 2 * (size_t)i + 1] << 8);
        uint32_t func_rva;

        if (ordinal >= nfuncs) continue;
        func_rva = pe_read32( base + funcs + 4 * (size_t)ordinal );
        if (!func_rva || func_rva > rva) continue;
        if (func_rva >= exp_rva && func_rva - exp_rva < exp_size) continue;   /* forwarder */
        if (found && func_rva <= best_rva) continue;
        best_rva = func_rva;
        best_name = pe_read32( base + names + 4 * (size_t)i );
        found = 1;
    }
    if (!found || best_name >= size || !memchr( base + best_name, 0, size - best_name )) return 0;
    snprintf( name, len, "%s", (const char *)(base + best_name) );
    *offset = rva - best_rva;
    return 1;
}

int ios_line_budget_take( unsigned int *count, unsigned int max )
{
    if (*count >= max) return 0;
    (*count)++;
    return 1;
}

void ios_mem_figures( uint64_t memsize, uint64_t app_avail, uint64_t page_size, struct ios_mem_figures *f )
{
    uint64_t total = memsize ? memsize : app_avail, avail, total_pages, avail_pages;

    if (!page_size) page_size = 0x1000;
    if (!total) total = page_size;
    avail = (app_avail && app_avail < total) ? app_avail : total;
    total_pages = total / page_size;
    avail_pages = avail / page_size;
    if (total_pages > 0xfffffffe) total_pages = 0xfffffffe;   /* the fields are 32-bit page counts */
    if (avail_pages > total_pages) avail_pages = total_pages;
    f->total_pages  = (uint32_t)total_pages;
    f->avail_pages  = (uint32_t)avail_pages;
    f->commit_limit = (uint32_t)total_pages + 1;
    f->committed    = (uint32_t)(total_pages - avail_pages);
}

/* ---------- spec 09 round 7 item 9 ---------- */

uint64_t ios_wow_stack_host( uint32_t guest, uint64_t base )
{
    return guest ? base + guest : 0;
}

uint32_t ios_wow_stack_guest( uint64_t host, uint64_t base )
{
    return (uint32_t)(host - base);
}

int ios_stack_guard( uint64_t page, uint64_t start, uint64_t end, uint64_t guaranteed, uint64_t host_page )
{
    if (!(page > start && page <= end)) return IOS_GUARD_NOT_STACK;
    return page >= start + host_page + guaranteed ? IOS_GUARD_GROW : IOS_GUARD_OVERFLOW;
}

/* ---------- Part E4/E5 ---------- */

uint64_t ios_wow_ceiling( int large_address_aware, const char *env_laa )
{
    if (!large_address_aware && env_laa && !strcmp( env_laa, "0" )) return IOS_2G;
    return IOS_4G;
}

int ios_wow_lowfirst( int large_address_aware, uint64_t ceiling, const char *env_lowfirst )
{
    if (large_address_aware || ceiling <= IOS_2G) return 0;
    return !(env_lowfirst && !strcmp( env_lowfirst, "0" ));
}

int ios_vm_translate_limits( uint64_t wow_base, uint64_t ceiling, uint64_t *low, uint64_t *high )
{
    if (!*high || *high >= IOS_4G) return 0;  /* no limit, or not a guest number */

    if (!wow_base)
    {
        /* a 64-bit process can't get memory below 4 GB */
        return (*high < IOS_LOWEST_ADDRESS) ? -1 : 0;
    }
    if (*low >= IOS_4G) return -1;  /* a guest high limit with a host low limit */
    if (*high > ceiling - 1) *high = ceiling - 1;
    if (*low < IOS_GRANULARITY) *low = IOS_GRANULARITY;
    if (*low > *high) return -1;
    *low += wow_base;
    *high += wow_base;
    return 0;
}

/* ---------- Part E2 ---------- */

static void win_log( const struct ios_win_ops *ops, const char *what, const struct ios_win_slot *slot )
{
    if (ops && ops->log) ops->log( ops->ctx, what, slot );
}

int ios_win_take( struct ios_win_table *t, const struct ios_win_ops *ops, const void *owner )
{
    int i;

    /* a free reservation */
    for (i = 0; i < IOS_WIN_SLOTS; i++)
    {
        struct ios_win_slot *slot = &t->slot[i];
        if (slot->state != IOS_WIN_FREE) continue;
        slot->state = IOS_WIN_RESERVED;
        slot->owner = owner;
        slot->peb = NULL;
        return i;
    }

    /* a released window: torn down only with no thread of its old process left */
    for (i = 0; i < IOS_WIN_SLOTS; i++)
    {
        struct ios_win_slot *slot = &t->slot[i];
        if (slot->state != IOS_WIN_RELEASED) continue;
        if (ops->threads_left( ops->ctx, slot ) && ops->alert_and_wait( ops->ctx, slot ))
        {
            slot->state = IOS_WIN_ABANDONED;
            win_log( ops, "abandoned: a thread of its old process is still there", slot );
            continue;
        }
        if (ops->teardown( ops->ctx, slot ))
        {
            slot->state = IOS_WIN_ABANDONED;
            win_log( ops, "abandoned: teardown failed", slot );
            continue;
        }
        win_log( ops, "torn down", slot );
        slot->state = IOS_WIN_RESERVED;
        slot->owner = owner;
        slot->peb = NULL;
        return i;
    }

    /* a new reservation */
    for (i = 0; i < IOS_WIN_SLOTS; i++)
    {
        struct ios_win_slot *slot = &t->slot[i];
        if (slot->state != IOS_WIN_EMPTY) continue;
        if (ops->reserve( ops->ctx, slot ))
        {
            win_log( ops, "no address space for another window", slot );
            return -1;
        }
        win_log( ops, "reserved", slot );
        slot->state = IOS_WIN_RESERVED;
        slot->owner = owner;
        slot->peb = NULL;
        return i;
    }
    win_log( ops, "every window slot is in use", NULL );
    return -1;
}

int ios_win_bind( struct ios_win_table *t, const void *owner, const void *peb )
{
    int i;

    for (i = 0; i < IOS_WIN_SLOTS; i++)
    {
        struct ios_win_slot *slot = &t->slot[i];
        if (slot->state != IOS_WIN_RESERVED || slot->owner != owner) continue;
        slot->peb = peb;
        slot->state = IOS_WIN_BOUND;
        return i;
    }
    return -1;
}

int ios_win_release( struct ios_win_table *t, const void *owner )
{
    int i;

    for (i = 0; i < IOS_WIN_SLOTS; i++)
    {
        struct ios_win_slot *slot = &t->slot[i];
        if (slot->owner != owner) continue;
        if (slot->state != IOS_WIN_BOUND && slot->state != IOS_WIN_RESERVED) continue;
        slot->state = IOS_WIN_RELEASED;
        slot->peb = NULL;
        return i;
    }
    return -1;
}

int ios_win_abandon_owner( struct ios_win_table *t, const void *owner )
{
    int i;

    for (i = 0; i < IOS_WIN_SLOTS; i++)
    {
        struct ios_win_slot *slot = &t->slot[i];
        if (slot->owner != owner || slot->state == IOS_WIN_EMPTY || slot->state == IOS_WIN_FREE) continue;
        slot->state = IOS_WIN_ABANDONED;
        slot->peb = NULL;
        return i;
    }
    return -1;
}

uint64_t ios_win_base_for_peb( const struct ios_win_table *t, const void *peb )
{
    int i;

    if (!peb) return 0;
    for (i = 0; i < IOS_WIN_SLOTS; i++)
        if (t->slot[i].state == IOS_WIN_BOUND && t->slot[i].peb == peb) return t->slot[i].base;
    return 0;
}

/* ---------- Part D ---------- */

/* hex digits only (no "0x", sign or spaces, as the app writes them), at most 16; returns the
 * character after them, or NULL */
static const char *parse_hex( const char *p, uint64_t *value )
{
    uint64_t v = 0;
    int n = 0;

    for (;; p++, n++)
    {
        unsigned d;

        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
        else break;
        if (n == 16) return NULL;
        v = (v << 4) | d;
    }
    if (!n) return NULL;
    *value = v;
    return p;
}

int ios_exewin_parse( const char *env, struct ios_exewin *w )
{
    uint64_t base, size;
    const char *p;

    memset( w, 0, sizeof(*w) );
    if (!env) return -1;
    if (!(p = parse_hex( env, &base )) || *p != ':') return -1;
    if (!(p = parse_hex( p + 1, &size )) || *p) return -1;
    if (!size || base + size < base) return -1;
    w->base = base;
    w->size = size;
    return 0;
}

int ios_exewin_fits( const struct ios_exewin *w, uint64_t base, uint64_t size )
{
    if (!w->size || !size) return 0;
    return base >= w->base && base - w->base <= w->size && size <= w->size - (base - w->base);
}

int ios_exewin_claim( struct ios_exewin *w, const void *owner, uint64_t base, uint64_t size,
                      uint64_t host_page )
{
    uint64_t rounded = round_up( size, host_page );

    if (w->owner || !ios_exewin_fits( w, base, rounded ) || (base & (host_page - 1))) return -1;
    w->owner = owner;
    w->claim_base = base;
    w->claim_size = rounded;
    return 0;
}

int ios_exewin_confirm( const struct ios_exewin *w, const void *owner, uint64_t base, uint64_t size,
                        uint64_t host_page )
{
    return w->owner && w->owner == owner && w->claim_base == base &&
           w->claim_size == round_up( size, host_page );
}

int ios_exewin_retire( struct ios_exewin *w, const void *owner, uint64_t *base, uint64_t *size )
{
    if (!w->owner || w->owner != owner) return 0;
    *base = w->claim_base;
    *size = w->claim_size;
    w->owner = NULL;
    w->claim_base = w->claim_size = 0;
    return 1;
}

/* ---------- clarification 12: the window as several kernel regions ---------- */

static int walk_stop( struct ios_exewin_walk *walk, int result )
{
    walk->result = result;
    return -1;
}

int ios_exewin_walk( uint64_t base, uint64_t size, ios_region_query query, void *ctx,
                     struct ios_exewin_walk *walk )
{
    uint64_t limit = base + size, addr = base;

    memset( walk, 0, sizeof(*walk) );
    walk->start = walk->end = walk->at = base;
    if (!size || limit < base) return walk_stop( walk, IOS_EXEWIN_WALK_GAP );

    for (;;)
    {
        uint64_t region = addr, region_size = 0;
        int protection = -1, kr;

        if (walk->regions == IOS_EXEWIN_MAX_REGIONS) return walk_stop( walk, IOS_EXEWIN_WALK_TOO_MANY );
        walk->at = addr;
        if ((kr = query( ctx, &region, &region_size, &protection )))
        {
            walk->kr = kr;
            walk->protection = -1;
            return walk_stop( walk, IOS_EXEWIN_WALK_QUERY_FAILED );
        }
        walk->protection = protection;
        walk->next = region;
        walk->next_end = region + region_size;
        /* the first region holds the base, each next one starts where the previous ended (an
         * empty or wrapping region counts as a gap) */
        if (walk->regions ? region != addr : region > base) return walk_stop( walk, IOS_EXEWIN_WALK_GAP );
        if (!region_size || region + region_size <= addr) return walk_stop( walk, IOS_EXEWIN_WALK_GAP );
        if (protection) return walk_stop( walk, IOS_EXEWIN_WALK_PROTECTION );
        if (!walk->regions++) walk->start = region;
        walk->end = addr = region + region_size;
        if (addr >= limit)
        {
            walk->result = IOS_EXEWIN_WALK_OK;
            return 0;
        }
    }
}

void ios_exewin_walk_describe( const struct ios_exewin_walk *walk, char *buf, size_t size )
{
    int n;

    if (!size) return;
    n = snprintf( buf, size, "exe window check: kr %d, %u regions 0x%llx-0x%llx, protection %d",
                  walk->kr, walk->regions, (unsigned long long)walk->start,
                  (unsigned long long)walk->end, walk->protection );
    if (n < 0 || (size_t)n >= size) return;
    buf += n;
    size -= n;
    switch (walk->result)
    {
    case IOS_EXEWIN_WALK_OK:
        break;
    case IOS_EXEWIN_WALK_QUERY_FAILED:
        snprintf( buf, size, "; refused: vm_region_64 failed at 0x%llx", (unsigned long long)walk->at );
        break;
    case IOS_EXEWIN_WALK_GAP:
        if (walk->next_end) snprintf( buf, size, "; refused: a gap at 0x%llx (next region 0x%llx-0x%llx)",
                                      (unsigned long long)walk->at, (unsigned long long)walk->next,
                                      (unsigned long long)walk->next_end );
        else snprintf( buf, size, "; refused: an empty or wrapping range" );
        break;
    case IOS_EXEWIN_WALK_PROTECTION:
        snprintf( buf, size, "; refused: region 0x%llx-0x%llx has protection %d",
                  (unsigned long long)walk->next, (unsigned long long)walk->next_end, walk->protection );
        break;
    case IOS_EXEWIN_WALK_TOO_MANY:
        snprintf( buf, size, "; refused: more than %d regions", IOS_EXEWIN_MAX_REGIONS );
        break;
    }
}

/* ---------- Part C ---------- */

const char *ios_dylib_dir( unsigned short machine, const char *pe_dir, const char *pe_dir_a64 )
{
    const char *dir = NULL;

    if (machine == 0x8664) dir = pe_dir;          /* IMAGE_FILE_MACHINE_AMD64: ARM64EC images */
    else if (machine == 0xaa64) dir = pe_dir_a64; /* IMAGE_FILE_MACHINE_ARM64 */
    return (dir && *dir) ? dir : NULL;
}

/* clarification 17: 64 KB-aligned images */
int ios_image_granular( const void *image )
{
    return !((uintptr_t)image & 0xffff);
}

int ios_dylib_take( int first_has_view, int first_no_own_view )
{
    return (first_has_view || first_no_own_view) ? IOS_DYLIB_TAKE_INSTANCE : IOS_DYLIB_TAKE_FIRST;
}

/* clarification 18: an image Windows moves anyway leaves the exe window free */
int ios_image_wants_window( unsigned short characteristics, unsigned short dll_characteristics,
                            uint32_t reloc_dir_size )
{
    const unsigned short relocs_stripped = 0x0001;   /* IMAGE_FILE_RELOCS_STRIPPED */
    const unsigned short aslr = 0x0040 | 0x0020;     /* DYNAMIC_BASE | HIGH_ENTROPY_VA */

    if (characteristics & relocs_stripped) return 1;
    if (!reloc_dir_size) return 1;
    return (dll_characteristics & aslr) != aslr;
}

static uint32_t read_le16( const unsigned char *p ) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t read_le32( const unsigned char *p )
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint32_t ios_pe_reloc_dir_size( const void *hdr, size_t len )
{
    /* PE format: e_lfanew at 0x3c; then "PE\0\0", the 20-byte file header (SizeOfOptionalHeader
     * at 16) and the optional header, whose NumberOfRvaAndSizes and data directories sit at 92
     * and 96 (PE32, magic 0x10b) or 108 and 112 (PE32+, magic 0x20b); each directory entry is a
     * VirtualAddress and a Size, and the relocation entry is number 5 */
    const unsigned char *p = hdr;
    const uint32_t reloc_index = 5;
    uint32_t lfanew, opt, opt_size, magic, count_off, dir_off, entry;

    if (!p || len < 0x40 || p[0] != 'M' || p[1] != 'Z') return 0;
    lfanew = read_le32( p + 0x3c );
    if (lfanew > len || len - lfanew < 4 + 20) return 0;
    if (memcmp( p + lfanew, "PE\0\0", 4 )) return 0;
    opt = lfanew + 4 + 20;
    opt_size = read_le16( p + lfanew + 4 + 16 );
    if (opt_size < 2 || len - opt < 2) return 0;
    magic = read_le16( p + opt );
    if (magic == 0x20b) { count_off = 108; dir_off = 112; }
    else if (magic == 0x10b) { count_off = 92; dir_off = 96; }
    else return 0;
    entry = dir_off + reloc_index * 8;
    if (opt_size < entry + 8 || len - opt < entry + 8) return 0;
    if (read_le32( p + opt + count_off ) <= reloc_index) return 0;
    return read_le32( p + opt + entry + 4 );
}

/* ---------- clarification 19: the header's ImageBase ---------- */

uint64_t ios_header_copy_size( uint32_t size_of_headers, uint64_t host_page, uint32_t lowest_rva )
{
    uint64_t h;

    if (!size_of_headers || !host_page) return 0;
    h = round_up( size_of_headers, host_page );
    return h <= lowest_rva ? h : 0;
}

/* the offset of ImageBase in hdr and its width (8: PE32+, 4: PE32), or 0 */
static size_t image_base_field( const unsigned char *p, size_t len, size_t *width )
{
    uint32_t lfanew, opt, opt_size, magic;

    if (!p || len < 0x40 || p[0] != 'M' || p[1] != 'Z') return 0;
    lfanew = read_le32( p + 0x3c );
    if (lfanew > len || len - lfanew < 4 + 20) return 0;
    if (memcmp( p + lfanew, "PE\0\0", 4 )) return 0;
    opt = lfanew + 4 + 20;
    opt_size = read_le16( p + lfanew + 4 + 16 );
    if (len - opt < 2 || opt_size < 2) return 0;
    magic = read_le16( p + opt );
    if (magic == 0x20b) *width = 8;
    else if (magic == 0x10b) *width = 4;
    else return 0;
    /* PE32+: ImageBase follows BaseOfCode at 24; PE32 has BaseOfData there, ImageBase at 28;
     * both end at 32 */
    if (opt_size < 32 || len - opt < 32) return 0;
    return opt + (*width == 8 ? 24 : 28);
}

int ios_pe_image_base( const void *hdr, size_t len, uint64_t *base )
{
    const unsigned char *p = hdr;
    size_t width, off = image_base_field( p, len, &width );

    if (!off) return 0;
    *base = read_le32( p + off );
    if (width == 8) *base |= (uint64_t)read_le32( p + off + 4 ) << 32;
    return 1;
}

int ios_pe_set_image_base( void *hdr, size_t len, uint64_t base )
{
    unsigned char *p = hdr;
    size_t width, off = image_base_field( p, len, &width ), i;

    if (!off) return 0;
    if (width == 4 && base >> 32) return 0;
    for (i = 0; i < width; i++) p[off + i] = (unsigned char)(base >> (8 * i));
    return 1;
}

int ios_dylib_place( const char *addr, const char *image, const char *data, const char *end,
                     const char *header_end, int header_copy, const char **next )
{
    if (header_copy && header_end && addr >= image && addr < header_end)
    {
        *next = header_end < end ? header_end : end;
        return IOS_PLACE_IMAGE_DATA;
    }
    if (addr < data)
    {
        *next = data < end ? data : end;
        return IOS_PLACE_IMAGE_CODE;
    }
    *next = end;
    return IOS_PLACE_IMAGE_DATA;
}

int ios_header_write_refused( const char *base, size_t size, const char *image, const char *header_end,
                              int header_copy )
{
    if (header_copy || !header_end || !image) return 0;
    return base >= image && base < header_end && size <= (size_t)(header_end - base);
}

int ios_dylib_path( const char *dir, const char *dll_path, char *buf, size_t size )
{
    const char *p, *name = dll_path;
    size_t len, i, pos;
    int n;

    if (!dir || !dll_path) return -1;
    for (p = dll_path; *p; p++) if (*p == '\\' || *p == '/') name = p + 1;
    if (!(len = strlen( name ))) return -1;
    n = snprintf( buf, size, "%s/lib", dir );
    if (n < 0 || (size_t)n >= size) return -1;
    pos = n;
    if (pos + len + sizeof(".dylib") > size) return -1;
    for (i = 0; i < len; i++)
    {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        buf[pos++] = c;
    }
    memcpy( buf + pos, ".dylib", sizeof(".dylib") );
    return 0;
}

/* clarification 4 (spec 18 Part B1): a named export of a mapped PE image */

static uint32_t pe_read32( const unsigned char *p )
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int pe_range_ok( size_t size, uint64_t off, uint64_t len )
{
    return off <= size && len <= size - off;
}

void *ios_pe_find_export( const void *image, size_t size, const char *name )
{
    const unsigned char *base = image, *nt, *exports;
    uint32_t nt_off, magic_off, dir_off, exp_rva, exp_size, count, names, funcs, ords, i;
    size_t name_len;

    if (!base || !name || !pe_range_ok( size, 0, 0x40 )) return NULL;
    if (base[0] != 'M' || base[1] != 'Z') return NULL;
    nt_off = pe_read32( base + 0x3c );
    if (!pe_range_ok( size, nt_off, 24 + 2 )) return NULL;
    nt = base + nt_off;
    if (nt[0] != 'P' || nt[1] != 'E' || nt[2] || nt[3]) return NULL;
    magic_off = nt_off + 24;
    switch (base[magic_off] | (base[magic_off + 1] << 8))
    {
    case 0x20b: dir_off = magic_off + 112; break;  /* PE32+: data directories at +112 */
    case 0x10b: dir_off = magic_off + 96; break;   /* PE32 */
    default: return NULL;
    }
    if (!pe_range_ok( size, dir_off, 8 )) return NULL;
    exp_rva = pe_read32( base + dir_off );
    exp_size = pe_read32( base + dir_off + 4 );
    if (!exp_rva || exp_size < 40 || !pe_range_ok( size, exp_rva, exp_size )) return NULL;
    exports = base + exp_rva;
    count = pe_read32( exports + 24 );  /* NumberOfNames */
    funcs = pe_read32( exports + 28 );
    names = pe_read32( exports + 32 );
    ords = pe_read32( exports + 36 );
    if (!pe_range_ok( size, names, (uint64_t)count * 4 ) || !pe_range_ok( size, ords, (uint64_t)count * 2 ))
        return NULL;
    name_len = strlen( name );

    for (i = 0; i < count; i++)
    {
        uint32_t name_rva = pe_read32( base + names + 4 * (size_t)i ), func_rva;
        unsigned int ordinal;

        if (!pe_range_ok( size, name_rva, name_len + 1 )) continue;
        if (memcmp( base + name_rva, name, name_len + 1 )) continue;
        ordinal = base[ords + 2 * (size_t)i] | (base[ords + 2 * (size_t)i + 1] << 8);
        if (!pe_range_ok( size, funcs, ((uint64_t)ordinal + 1) * 4 )) return NULL;
        func_rva = pe_read32( base + funcs + 4 * (size_t)ordinal );
        if (!func_rva || func_rva >= size) return NULL;
        if (func_rva >= exp_rva && func_rva < exp_rva + exp_size) return NULL;  /* forwarder */
        return (void *)(base + func_rva);
    }
    return NULL;
}

/* ---------- Part B ---------- */

int ios_vm_exec_prot( int place, int unix_prot, int *strip )
{
    *strip = 0;
    switch (place)
    {
    case IOS_PLACE_IMAGE_CODE:
        return -1;  /* already executable, never changes */
    case IOS_PLACE_IMAGE_DATA:
        if (unix_prot & 4) *strip = 1;
        return unix_prot & ~4;
    case IOS_PLACE_GUEST:
        /* x86 code is data for the CPU module; PAGE_EXECUTE alone becomes readable */
        if (!(unix_prot & 4)) return unix_prot;
        unix_prot &= ~4;
        return unix_prot ? unix_prot : 1;
    default:
        if (unix_prot & 4) *strip = 1;
        return unix_prot & ~4;
    }
}

/* ---------- clarification 9: our builtins only ---------- */

int ios_image_takes_dylib( int wine_builtin_marker, int loaded_as_builtin, unsigned short machine,
                           int is_hybrid )
{
    if (machine == 0xaa64 || is_hybrid) return 1;   /* 9a: native ARM code */
    return wine_builtin_marker || loaded_as_builtin;
}

/* ---------- clarification 8: image machine against process ---------- */

int ios_image_fits_process( unsigned short main_machine, unsigned short image_machine, int is_hybrid )
{
    if (image_machine != 0x8664 && image_machine != 0xaa64) return 1;   /* not a 64-bit image */
    switch (main_machine)
    {
    case 0xaa64: return image_machine == 0xaa64;                         /* plain ARM64 */
    case 0x8664: return image_machine == 0x8664 || is_hybrid;            /* x64 (ARM64EC) */
    case 0x014c: return !(image_machine == 0x8664 && is_hybrid);         /* WoW64: no ARM64EC (cl. 11) */
    default:     return 1;                                               /* not known */
    }
}

/* ---------- clarification 10: the calling process's loaded copy ---------- */

int ios_dylib_view_reusable( int starts_at_image, int is_dylib_view, const void *view_owner,
                             const void *owner )
{
    return starts_at_image && is_dylib_view && owner && view_owner == owner;
}

/* ---------- clarification 13: allocation lines ---------- */

int ios_alloc_log_kind( uint32_t type, int base_given, uint32_t status )
{
    if (status) return IOS_ALLOC_LOG_FAILED;
    if ((type & 0x2000 /* MEM_RESERVE */) && base_given) return IOS_ALLOC_LOG_FIXED;
    return IOS_ALLOC_LOG_NONE;
}

/* clarification 14 B: lines are counted when written; the 513th is the suppression line */
static void alloc_log_write( struct ios_alloc_log *log, ios_alloc_line_fn out, void *ctx, const char *line )
{
    char buf[96];

    if (log->lines < IOS_ALLOC_LOG_CAP) out( ctx, line );
    else if (log->lines == IOS_ALLOC_LOG_CAP)
    {
        snprintf( buf, sizeof(buf), "alloc: further allocation lines suppressed (%u so far)", log->lines );
        out( ctx, buf );
    }
    else return;
    log->lines++;
}

void ios_alloc_log_flush( struct ios_alloc_log *log, ios_alloc_line_fn out, void *ctx )
{
    const struct ios_alloc_event *ev = &log->first;
    char line[256], range[64] = "";
    uint64_t step;

    if (!log->count) return;
    if (log->count == 1)
    {
        if (ev->has_range) snprintf( range, sizeof(range), " range %#llx-%#llx",
                                     (unsigned long long)ev->range_low, (unsigned long long)ev->range_high );
        snprintf( line, sizeof(line),
                  "alloc failed: base %#llx size %#llx type %#x prot %#x zero_bits %llu status %#x%s",
                  (unsigned long long)ev->base, (unsigned long long)ev->size, ev->type, ev->prot,
                  (unsigned long long)ev->zero_bits, ev->status, range );
    }
    else
    {
        step = log->step < 0 ? (uint64_t)0 - (uint64_t)log->step : (uint64_t)log->step;
        snprintf( line, sizeof(line),
                  "alloc failed x%u: bases %#llx..%#llx step %s%#llx size %#llx type %#x prot %#x status %#x",
                  log->count, (unsigned long long)ev->base, (unsigned long long)log->last,
                  log->step < 0 ? "-" : "", (unsigned long long)step, (unsigned long long)ev->size,
                  ev->type, ev->prot, ev->status );
    }
    log->count = 0;
    alloc_log_write( log, out, ctx, line );
}

/* whether ev continues the pending run */
static int alloc_run_continues( const struct ios_alloc_log *log, const struct ios_alloc_event *ev )
{
    const struct ios_alloc_event *first = &log->first;
    int64_t step = (int64_t)(ev->base - log->last);

    if (!log->count) return 0;
    if (ev->size != first->size || ev->type != first->type || ev->prot != first->prot ||
        ev->status != first->status) return 0;
    return log->count == 1 || step == log->step;
}

void ios_alloc_log_event( struct ios_alloc_log *log, int kind, const struct ios_alloc_event *ev,
                          ios_alloc_line_fn out, void *ctx )
{
    char line[256];

    if (kind == IOS_ALLOC_LOG_FAILED && alloc_run_continues( log, ev ))
    {
        if (log->count == 1) log->step = (int64_t)(ev->base - log->last);
        log->last = ev->base;
        if (++log->count >= IOS_ALLOC_RUN_MAX) ios_alloc_log_flush( log, out, ctx );
        return;
    }
    ios_alloc_log_flush( log, out, ctx );   /* this call doesn't continue the run: it ends */
    if (kind == IOS_ALLOC_LOG_FAILED)
    {
        log->first = *ev;
        log->last = ev->base;
        log->step = 0;
        log->count = 1;
    }
    else if (kind == IOS_ALLOC_LOG_FIXED)
    {
        snprintf( line, sizeof(line), "alloc at %#llx size %#llx type %#x prot %#x: status %#x, got %#llx size %#llx",
                  (unsigned long long)ev->base, (unsigned long long)ev->size, ev->type, ev->prot,
                  ev->status, (unsigned long long)ev->got, (unsigned long long)ev->got_size );
        alloc_log_write( log, out, ctx, line );
    }
}

/* ---------- clarification 15: large memory events ---------- */

int ios_mem_event_wanted( int op, uint64_t size )
{
    switch (op)
    {
    case IOS_MEM_IMAGE: return 1;
    case IOS_MEM_ALLOC:
    case IOS_MEM_FREE:
    case IOS_MEM_MAP:
    case IOS_MEM_UNMAP: return size >= IOS_MEM_EVENT_MIN;
    default:            return 0;
    }
}

int ios_mem_event_take( unsigned int *lines )
{
    if (*lines > IOS_MEM_EVENT_CAP) return IOS_MEM_LINE_NONE;
    return (*lines)++ < IOS_MEM_EVENT_CAP ? IOS_MEM_LINE_WRITE : IOS_MEM_LINE_SUPPRESS;
}

/* ---------- clarification 14 A: memory outside Wine's views ---------- */

#define IOS_64K 0x10000ull

int ios_free_region_answer( uint64_t base, uint64_t gap_end, int wine_reserved, int host_found,
                            uint64_t host_start, uint64_t host_end, uint64_t *alloc_base,
                            uint64_t *region_end )
{
    uint64_t block = base & ~(IOS_64K - 1), free_end, end;

    *alloc_base = 0;
    *region_end = gap_end;
    if (wine_reserved) return IOS_FREE_UPSTREAM;

    if (host_found && host_start <= base && base < host_end)
    {
        end = (host_end + IOS_64K - 1) & ~(IOS_64K - 1);
        *alloc_base = host_start & ~(IOS_64K - 1);
        *region_end = end < gap_end ? end : gap_end;
        return IOS_FREE_RESERVED;
    }

    free_end = host_found ? host_start & ~(IOS_64K - 1) : gap_end;
    if (free_end > gap_end) free_end = gap_end;
    if (free_end >= block + IOS_64K && free_end > base)
    {
        *region_end = free_end;
        return IOS_FREE_FREE;
    }

    /* less than one 64 KB block left: in use */
    end = host_found ? (host_end + IOS_64K - 1) & ~(IOS_64K - 1) : gap_end;
    if (end < block + IOS_64K) end = block + IOS_64K;
    *alloc_base = block;
    *region_end = end < gap_end ? end : gap_end;
    return IOS_FREE_RESERVED;
}

/* ---------- Part E4: what a window holds ---------- */

int ios_win_request_in_window( uint64_t base, uint64_t range_low, uint64_t range_high )
{
    if (!base) return 0;
    return range_low >= base && range_high <= base + IOS_4G && range_low < range_high;
}

/* ---------- Part E4: modules named by guest address ---------- */

int ios_module_match( uint64_t registered, uint64_t query, uint64_t wow_base )
{
    if (!query) return 0;
    if (registered == query) return 1;
    return wow_base && query < IOS_4G && registered == wow_base + query;
}

/* ---------- clarification 7: shared image sections ---------- */

int ios_shared_section_shareable( uint64_t rva, uint64_t map_size, uint64_t host_page )
{
    if (!host_page || !map_size) return 0;
    return !(rva % host_page) && !(map_size % host_page);
}

/* ---------- clarification 1: low windows ----------
 * A slot is claimed by compare-and-swap of its state (FREE -> BUSY -> LIVE, LIVE -> BUSY ->
 * FREE). Each change of its fields happens between two increments of seq (odd while they
 * change), so a reader that sees the same even seq before and after reading them read one
 * consistent window, even if the slot was reused meanwhile. */

enum { LW_FREE, LW_BUSY, LW_LIVE };

struct lowwin
{
    _Atomic unsigned int  seq;
    _Atomic int           state;
    _Atomic uint64_t      low, size, real;
    _Atomic(const void *) owner;
    _Atomic unsigned int  serviced;   /* accesses serviced through it (spec 11 cl. 1) */
};

static struct lowwin lowwins[IOS_LOWWIN_SLOTS];

static void lw_begin( struct lowwin *w )
{
    atomic_fetch_add_explicit( &w->seq, 1, memory_order_relaxed );
    atomic_thread_fence( memory_order_release );
}

static void lw_end( struct lowwin *w )
{
    atomic_fetch_add_explicit( &w->seq, 1, memory_order_release );
}

int ios_lowwin_add( uint64_t low, uint64_t size, uint64_t real, const void *owner )
{
    int i;

    for (i = 0; i < IOS_LOWWIN_SLOTS; i++)
    {
        struct lowwin *w = &lowwins[i];
        int expected = LW_FREE;

        if (!atomic_compare_exchange_strong( &w->state, &expected, LW_BUSY )) continue;
        lw_begin( w );
        atomic_store_explicit( &w->low, low, memory_order_relaxed );
        atomic_store_explicit( &w->size, size, memory_order_relaxed );
        atomic_store_explicit( &w->real, real, memory_order_relaxed );
        atomic_store_explicit( &w->owner, owner, memory_order_relaxed );
        atomic_store_explicit( &w->serviced, 0, memory_order_relaxed );
        atomic_store_explicit( &w->state, LW_LIVE, memory_order_relaxed );
        lw_end( w );
        return 0;
    }
    return -1;
}

void ios_lowwin_remove_owner( const void *owner )
{
    int i;

    if (!owner) return;
    for (i = 0; i < IOS_LOWWIN_SLOTS; i++)
    {
        struct lowwin *w = &lowwins[i];
        int expected = LW_LIVE;

        if (atomic_load_explicit( &w->owner, memory_order_relaxed ) != owner) continue;
        if (!atomic_compare_exchange_strong( &w->state, &expected, LW_BUSY )) continue;
        if (atomic_load_explicit( &w->owner, memory_order_relaxed ) != owner)
        {
            atomic_store( &w->state, LW_LIVE );  /* reused by another owner meanwhile */
            continue;
        }
        lw_begin( w );
        atomic_store_explicit( &w->owner, NULL, memory_order_relaxed );
        atomic_store_explicit( &w->size, 0, memory_order_relaxed );
        lw_end( w );
        atomic_store_explicit( &w->state, LW_FREE, memory_order_release );
    }
}

/* one consistent read of a slot: 1 and the fields if it is a live window, 0 otherwise */
static int lw_read( struct lowwin *w, uint64_t *low, uint64_t *size, uint64_t *real, const void **owner )
{
    for (;;)
    {
        unsigned int seq = atomic_load_explicit( &w->seq, memory_order_acquire );
        int state;

        if (seq & 1) continue;  /* being written: a few stores, try again */
        state = atomic_load_explicit( &w->state, memory_order_relaxed );
        *low = atomic_load_explicit( &w->low, memory_order_relaxed );
        *size = atomic_load_explicit( &w->size, memory_order_relaxed );
        *real = atomic_load_explicit( &w->real, memory_order_relaxed );
        *owner = atomic_load_explicit( &w->owner, memory_order_relaxed );
        atomic_thread_fence( memory_order_acquire );
        if (atomic_load_explicit( &w->seq, memory_order_relaxed ) != seq) continue;
        return state == LW_LIVE && *size;
    }
}

int ios_lowwin_find( uint64_t addr, const void *peb, uint64_t *real_ret )
{
    uint64_t any = 0, low, size, real;
    const void *owner;
    int i, any_slot = -1;

    for (i = 0; i < IOS_LOWWIN_SLOTS; i++)
    {
        if (atomic_load_explicit( &lowwins[i].state, memory_order_relaxed ) == LW_FREE) continue;
        if (!lw_read( &lowwins[i], &low, &size, &real, &owner )) continue;
        if (addr < low || addr - low >= size) continue;
        real += addr - low;
        if (!peb || owner == peb)               /* no PEB known: any match; else its own wins */
        {
            *real_ret = real;
            return i;
        }
        if (!owner && any_slot == -1)           /* an owner-NULL one otherwise */
        {
            any = real;
            any_slot = i;
        }
    }
    *real_ret = any;
    return any_slot;
}

uint64_t ios_lowwin_lookup( uint64_t addr, const void *peb )
{
    uint64_t real;

    return (ios_lowwin_find( addr, peb, &real ) >= 0) ? real : 0;
}

unsigned int ios_lowwin_note_service( int slot )
{
    if (slot < 0 || slot >= IOS_LOWWIN_SLOTS) return 0;
    return atomic_fetch_add_explicit( &lowwins[slot].serviced, 1, memory_order_relaxed ) + 1;
}

void ios_lowwin_reset(void)
{
    int i;

    for (i = 0; i < IOS_LOWWIN_SLOTS; i++)
    {
        struct lowwin *w = &lowwins[i];

        lw_begin( w );
        atomic_store( &w->owner, NULL );
        atomic_store( &w->size, 0 );
        lw_end( w );
        atomic_store( &w->state, LW_FREE );
    }
}

/* ---------- clarification 16: the address an image view's caller asked for ---------- */

uint64_t ios_image_asked_base( uint64_t asked )
{
    return asked & ~0xffffull;
}

char *ios_image_asked_note( char *buf, size_t len, uint64_t asked, uint64_t limit, uint64_t got,
                            uint64_t preferred )
{
    int n;

    if (!len) return buf;
    buf[0] = 0;
    if (got == preferred) return buf;
    n = asked ? snprintf( buf, len, ", asked %#llx", (unsigned long long)asked )
              : snprintf( buf, len, ", asked any" );
    if (limit && n > 0 && (size_t)n < len)
        snprintf( buf + n, len - (size_t)n, ", limit %#llx", (unsigned long long)limit );
    return buf;
}
