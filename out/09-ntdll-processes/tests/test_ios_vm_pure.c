// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 10 Part G: host tests of the pure parts of memory on iOS (ntdll-unix/ios_vm_pure.c), with
// fake bases: the highest user address, limit translation for guest ceilings, the
// large-address-aware rules, the window slot state machine, the exe-window claim/confirm/retire
// with host-page rounding, the exe-window check over several kernel regions (clarification 12),
// the dylib folder choice and path, the executable-request rules and the low windows
// (clarification 1, also under concurrent use).
//
//   cc -std=c11 -Wall -pthread -I../ntdll-unix ../ntdll-unix/ios_vm_pure.c test_ios_vm_pure.c -o t && ./t

#define _DEFAULT_SOURCE   /* MAP_ANONYMOUS with -std=c11 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "ios_vm_pure.h"

static int failures, checks;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond ); } } while (0)

#define CHECK_STR(a, b) do { checks++; if (strcmp( (a), (b) )) { failures++; \
    printf( "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b) ); } } while (0)

#define WIN_LIMIT  0x7fffffff0000ull
#define B          0x500000000ull     /* a fake guest window base, 4 GB aligned */
#define HOST_PAGE  0x4000ull

/* ---------- Part A2 ---------- */

static void test_user_limit(void)
{
    /* rounded down to 64 KB */
    CHECK( ios_vm_user_limit( 0xfc0001234ull, WIN_LIMIT ) == 0xfc0000000ull );
    CHECK( ios_vm_user_limit( 0x1000000000ull, WIN_LIMIT ) == 0x1000000000ull );
    /* never more than the Windows limit; unknown gives the Windows limit */
    CHECK( ios_vm_user_limit( 0x800000000000ull, WIN_LIMIT ) == WIN_LIMIT );
    CHECK( ios_vm_user_limit( 0, WIN_LIMIT ) == WIN_LIMIT );
}

/* ---------- spec 09 round 6: the reported limit, large reservations ---------- */

static void test_big_reserve(void)
{
    char line[160];
    unsigned int count = 0, i, taken = 0;

    /* the reported highest address is the allocator's limit less one: 512 GB on the device,
     * never Windows' 128 TB */
    CHECK( ios_vm_reported_highest( ios_vm_user_limit( 0x8000000000ull, WIN_LIMIT ) ) == 0x7fffffffffull );
    CHECK( ios_vm_reported_highest( ios_vm_user_limit( 0x800000000000ull, WIN_LIMIT ) ) == WIN_LIMIT - 1 );
    CHECK( ios_vm_reported_highest( ios_vm_user_limit( 0x8000000000ull, WIN_LIMIT ) ) < 0x40000000000ull );

    /* which calls are logged: reservations of 1 GB or more, placeholder or not */
    CHECK( ios_big_reserve_due( 0x42000, 0x40000000 ) );
    CHECK( ios_big_reserve_due( 0x2000, 0xec000000 ) );
    CHECK( ios_big_reserve_due( 0x3000, 0x40000000 ) );
    CHECK( !ios_big_reserve_due( 0x2000, 0x3fff0000 ) );
    CHECK( !ios_big_reserve_due( 0x1000, 0x80000000 ) );   /* a commit alone */

    /* the line, failure and success */
    ios_big_reserve_line( line, sizeof(line), 0xec000000, 0x40000000000ull, 0x42000, 0xc000000d, 0, 3,
                          IOS_PLACED_OTHER );
    CHECK_STR( line, "[vm] reserve 0xec000000 at 0x40000000000 (type 0x42000): 0xc000000d -> 0 (process 3)" );
    ios_big_reserve_line( line, sizeof(line), 0x40000000, 0, 0x2000, 0, 0x2a0000000ull, 17, IOS_PLACED_IOS );
    CHECK_STR( line, "[vm] reserve 0x40000000 at any (type 0x2000): 0 -> 0x2a0000000 (process 17, iOS placed)" );
    ios_big_reserve_line( line, sizeof(line), 0x40000000, 0x200000000ull, 0x2000, 0xc0000018, 0x200000000ull, 4,
                          IOS_PLACED_HOST );
    CHECK_STR( line, "[vm] reserve 0x40000000 at 0x200000000 (type 0x2000): 0xc0000018 -> 0 (process 4)" );
    /* item 15: where a success went */
    ios_big_reserve_line( line, sizeof(line), 0x100000000ull, 0, 0x2000, 0, 0x6f00000000ull, 17, IOS_PLACED_HOST );
    CHECK_STR( line, "[vm] reserve 0x100000000 at any (type 0x2000): 0 -> 0x6f00000000 (process 17, host range)" );
    ios_big_reserve_line( line, sizeof(line), 0x40000000, 0x300000000ull, 0x2000, 0, 0x300000000ull, 2,
                          IOS_PLACED_OTHER );
    CHECK_STR( line, "[vm] reserve 0x40000000 at 0x300000000 (type 0x2000): 0 -> 0x300000000 (process 2)" );

    /* at most 32 lines per process */
    for (i = 0; i < 40; i++) taken += ios_line_budget_take( &count, IOS_BIG_RESERVE_LINES );
    CHECK( taken == 32 && count == 32 );
    CHECK( !ios_line_budget_take( &count, IOS_BIG_RESERVE_LINES ) );
}

/* ---------- spec 09 round 6 item 15: the largest free host range ---------- */

#define LO   0x100010000ull     /* address_space_start */
#define HI   0x8000000000ull    /* the device's user limit */
#define GB1  0x40000000ull

struct hm_region { uint64_t start, end; int prot; };
struct hm_map
{
    struct hm_region r[96];
    unsigned int       count;
    int                backwards;   /* answer every query with the first region */
};

static void hm_add( struct hm_map *m, uint64_t start, uint64_t end, int prot )
{
    unsigned int i = m->count++;

    while (i > 0 && m->r[i - 1].start > start)
    {
        m->r[i] = m->r[i - 1];
        i--;
    }
    m->r[i].start = start;
    m->r[i].end = end;
    m->r[i].prot = prot;
}

/* vm_region_64's rule: the region holding *addr, or the next one above it */
static int hm_region( void *ctx, uint64_t *addr, uint64_t *size, int *prot )
{
    struct hm_map *m = ctx;
    unsigned int i;

    for (i = 0; i < m->count; i++)
        if (m->backwards || m->r[i].end > *addr)
        {
            *addr = m->r[i].start;
            *size = m->r[i].end - m->r[i].start;
            *prot = m->r[i].prot;
            return 0;
        }
    return 1;   /* KERN_INVALID_ADDRESS: nothing above */
}

/* the layout test build 111 suggests: the app's image and the exe window low, a system band in
 * two regions, then nothing iOS placed until a 1.4 GB reservation at 0x7000000000, the session's
 * mappings above it and thread blocks at the top */
static void hm_device( struct hm_map *m )
{
    memset( m, 0, sizeof(*m) );
    hm_add( m, 0x100000000ull, 0x120000000ull, 5 );
    hm_add( m, 0x140000000ull, 0x160000000ull, 0 );
    hm_add( m, 0x180000000ull, 0x200000000ull, 1 );
    hm_add( m, 0x200000000ull, 0x300000000ull, 1 );
    hm_add( m, 0x7000000000ull, 0x7058000000ull, 0 );
    hm_add( m, 0x7100000000ull, 0x7110000000ull, 3 );
    hm_add( m, 0x7ff0000000ull, 0x8000000000ull, 3 );
}

static const struct ios_vm_range *find_range( const struct ios_vm_range *r, unsigned int n, uint64_t start )
{
    unsigned int i;

    for (i = 0; i < n; i++) if (r[i].start == start) return &r[i];
    return NULL;
}

static void test_host_scan(void)
{
    struct ios_vm_scan scan;
    struct hm_map m;
    const struct ios_vm_range *r;
    uint64_t smallest = ~0ull, largest = 0, cursor;
    unsigned int i;

    /* free ranges of 1 GB or more, mapped runs of 1 GB or more (adjacent regions together) */
    hm_device( &m );
    CHECK( !ios_vm_scan( LO, HI, GB1, GB1, hm_region, &m, &scan ) );
    CHECK( scan.free_count == 3 );
    CHECK( (r = find_range( scan.free, scan.free_count, 0x300000000ull )) && r->end == 0x7000000000ull );
    CHECK( (r = find_range( scan.free, scan.free_count, 0x7058000000ull )) && r->end == 0x7100000000ull );
    CHECK( (r = find_range( scan.free, scan.free_count, 0x7110000000ull )) && r->end == 0x7ff0000000ull );
    CHECK( scan.free_total == 0x7cc8000000ull );   /* every hole, the two 512 MB ones too */
    CHECK( scan.used_count == 2 );
    CHECK( (r = find_range( scan.used, scan.used_count, 0x180000000ull )) && r->end == 0x300000000ull &&
           r->regions == 2 && r->prot == 1 && r->tag == -1 && r->share == -1 );
    CHECK( (r = find_range( scan.used, scan.used_count, 0x7000000000ull )) && r->end == 0x7058000000ull &&
           r->regions == 1 && r->prot == 0 );

    /* the walk starts inside the first region (lo is cut to it) and ends at hi */
    CHECK( !ios_vm_scan( 0x110000000ull, 0x7080000000ull, 0x10000, 0, hm_region, &m, &scan ) );
    CHECK( (r = find_range( scan.used, scan.used_count, 0x110000000ull )) && r->end == 0x120000000ull );
    CHECK( (r = find_range( scan.used, scan.used_count, 0x7000000000ull )) && r->end == 0x7058000000ull );
    CHECK( (r = find_range( scan.free, scan.free_count, 0x7058000000ull )) && r->end == 0x7080000000ull );
    CHECK( !find_range( scan.used, scan.used_count, 0x7100000000ull ) );

    /* none recorded with UINT64_MAX */
    CHECK( !ios_vm_scan( LO, HI, GB1, UINT64_MAX, hm_region, &m, &scan ) );
    CHECK( scan.used_count == 0 && scan.free_count == 3 );

    /* an empty map: one free range, lo to hi */
    memset( &m, 0, sizeof(m) );
    CHECK( !ios_vm_scan( LO, HI, GB1, GB1, hm_region, &m, &scan ) );
    CHECK( scan.free_count == 1 && scan.free[0].start == LO && scan.free[0].end == HI && scan.used_count == 0 );
    CHECK( scan.free_total == HI - LO );

    /* a region answer that doesn't move forward stops the walk */
    hm_device( &m );
    m.backwards = 1;
    CHECK( ios_vm_scan( LO, HI, GB1, GB1, hm_region, &m, &scan ) == -1 );

    /* more holes than slots: the largest IOS_VM_SCAN_MAX stay */
    memset( &m, 0, sizeof(m) );
    for (i = 0, cursor = LO; i < 40; i++)
    {
        cursor += (uint64_t)(i + 1) << 20;   /* a hole of i + 1 MB */
        hm_add( &m, cursor, cursor + 0x10000, 3 );
        cursor += 0x10000;
    }
    CHECK( !ios_vm_scan( LO, HI, 0x10000, UINT64_MAX, hm_region, &m, &scan ) );
    CHECK( scan.free_count == IOS_VM_SCAN_MAX );
    for (i = 0; i < scan.free_count; i++)
    {
        uint64_t size = scan.free[i].end - scan.free[i].start;
        if (size < smallest) smallest = size;
        if (size > largest) largest = size;
    }
    CHECK( smallest == 10ull << 20 );   /* holes of 1-9 MB out */
    CHECK( largest == HI - cursor );
}

static void test_host_pick(void)
{
    struct ios_vm_range r[3];
    struct ios_vm_scan scan;
    struct hm_map m;
    uint64_t addr = 0;
    int i436;

    hm_device( &m );
    CHECK( !ios_vm_scan( LO, HI, GB1, UINT64_MAX, hm_region, &m, &scan ) );

    /* the largest range that holds it, at its top */
    i436 = ios_vm_pick_range( scan.free, scan.free_count, 0x1000000000ull, 0xffff, LO, HI, 0, &addr );
    CHECK( i436 >= 0 && scan.free[i436].start == 0x300000000ull && addr == 0x6000000000ull );

    /* the boot probe: the largest range below the band, 1 GB at its top */
    CHECK( ios_vm_pick_range( scan.free, scan.free_count, GB1, 0xffff, LO, IOS_VM_BAND_START, 0, &addr ) == i436 );
    CHECK( addr == 0x6fc0000000ull );

    /* ranges below the band unusable (a refused probe): the band's largest, at its top */
    CHECK( ios_vm_pick_range( scan.free, scan.free_count, 0x100000000ull, 0xffff, IOS_VM_BAND_START, HI, 0,
                              &addr ) >= 0 );
    CHECK( addr == 0x7ef0000000ull );
    CHECK( ios_vm_pick_range( scan.free, scan.free_count, 0x1000000000ull, 0xffff, IOS_VM_BAND_START, HI, 0,
                              &addr ) == -1 );   /* 64 GB: more than the band's 59.5 GB */

    /* a skipped (refused) range: the next largest */
    CHECK( ios_vm_pick_range( scan.free, scan.free_count, 0x100000000ull, 0xffff, LO, HI, 1ull << i436, &addr ) >= 0 );
    CHECK( addr == 0x7ef0000000ull );

    /* too large anywhere; size 0 */
    CHECK( ios_vm_pick_range( scan.free, scan.free_count, 0x7000000000ull, 0xffff, LO, HI, 0, &addr ) == -1 );
    CHECK( ios_vm_pick_range( scan.free, scan.free_count, 0, 0xffff, LO, HI, 0, &addr ) == -1 );

    /* alignment: the highest aligned address, never below the range's start */
    memset( r, 0, sizeof(r) );
    r[0].start = 0x10000000ull; r[0].end = 0x10123000ull;
    CHECK( ios_vm_pick_range( r, 1, 0x100000, 0xffff, 0, HI, 0, &addr ) == 0 && addr == 0x10020000ull );
    r[0].start = 0x10008000ull; r[0].end = 0x10109000ull;   /* 0x10009000 aligns down to below 0x10008000 */
    CHECK( ios_vm_pick_range( r, 1, 0x100000, 0xffff, 0, HI, 0, &addr ) == -1 );
    CHECK( ios_vm_pick_range( r, 1, 0x100000, 0x3fff, 0, HI, 0, &addr ) == 0 && addr == 0x10008000ull );

    /* ties: the lower */
    r[0].start = 0x900000000ull; r[0].end = 0xa00000000ull;
    r[1].start = 0x500000000ull; r[1].end = 0x600000000ull;
    r[2].start = 0x700000000ull; r[2].end = 0x780000000ull;
    CHECK( ios_vm_pick_range( r, 3, GB1, 0xffff, 0, HI, 0, &addr ) == 1 && addr == 0x5c0000000ull );
}

/* item 15's loop over a fake map: try_map refuses below refuse_below (shown free, never mapped);
 * the first `steal` tries find 64 KB at the top of their range mapped meanwhile */
struct hm_place
{
    struct hm_map map;
    uint64_t        refuse_below;
    int             steal;
    unsigned int    scans;
};

static int place_scan( void *ctx, uint64_t min_free, struct ios_vm_scan *scan )
{
    struct hm_place *p = ctx;

    p->scans++;
    return ios_vm_scan( LO, HI, min_free, UINT64_MAX, hm_region, &p->map, scan );
}

static int place_try( void *ctx, uint64_t addr, uint64_t size )
{
    struct hm_place *p = ctx;

    if (addr < p->refuse_below) return IOS_TRY_REFUSED;
    if (p->steal)
    {
        p->steal--;
        hm_add( &p->map, addr + size - 0x10000, addr + size, 3 );
        return IOS_TRY_TAKEN;
    }
    hm_add( &p->map, addr, addr + size, 0 );
    return IOS_TRY_OK;
}

static void test_host_place(void)
{
    struct hm_place p;
    uint64_t addr = 0;
    unsigned int tries;

    /* 64 GB, then 32 GB: the top of the largest range, each below the one before */
    memset( &p, 0, sizeof(p) );
    hm_device( &p.map );
    CHECK( !ios_vm_place( 0x1000000000ull, 0xffff, LO, HI, place_scan, place_try, &p, &addr, &tries ) );
    CHECK( addr == 0x6000000000ull && tries == 1 && p.scans == 1 );
    CHECK( !ios_vm_place( 0x800000000ull, 0xffff, LO, HI, place_scan, place_try, &p, &addr, &tries ) );
    CHECK( addr == 0x5800000000ull && tries == 1 );

    /* refused (iOS shows the range free but won't map it): the next range, same walk */
    memset( &p, 0, sizeof(p) );
    hm_device( &p.map );
    p.refuse_below = IOS_VM_BAND_START;
    p.scans = 0;
    CHECK( !ios_vm_place( 0x100000000ull, 0xffff, LO, HI, place_scan, place_try, &p, &addr, &tries ) );
    CHECK( addr == 0x7ef0000000ull && tries == 2 && p.scans == 1 );

    /* taken meanwhile: walk again, and take what is left */
    memset( &p, 0, sizeof(p) );
    hm_device( &p.map );
    p.steal = 1;
    CHECK( !ios_vm_place( 0x100000000ull, 0xffff, LO, HI, place_scan, place_try, &p, &addr, &tries ) );
    CHECK( addr == 0x6effff0000ull && tries == 2 && p.scans == 2 );

    /* taken every time: at most IOS_HOST_RANGE_REWALKS walks again, then the usual path */
    memset( &p, 0, sizeof(p) );
    hm_device( &p.map );
    p.steal = 100;
    CHECK( ios_vm_place( 0x100000000ull, 0xffff, LO, HI, place_scan, place_try, &p, &addr, &tries ) == -1 );
    CHECK( p.scans == 1 + IOS_HOST_RANGE_REWALKS && tries == 1 + IOS_HOST_RANGE_REWALKS );

    /* nothing fits: no try, the usual path */
    memset( &p, 0, sizeof(p) );
    hm_device( &p.map );
    CHECK( ios_vm_place( 0x9000000000ull, 0xffff, LO, HI, place_scan, place_try, &p, &addr, &tries ) == -1 );
    CHECK( tries == 0 && p.scans == 1 );

    /* below the band unusable (a refused probe): 64 GB doesn't fit in the band */
    CHECK( ios_vm_place( 0x1000000000ull, 0xffff, ios_vm_host_floor( IOS_PROBE_REFUSED, LO ), HI,
                         place_scan, place_try, &p, &addr, &tries ) == -1 );

    /* which requests, and the floor after each probe outcome */
    CHECK( ios_vm_host_range_wanted( 0, IOS_HOST_RANGE_MIN ) );
    CHECK( ios_vm_host_range_wanted( 0, 0x800000000ull ) );
    CHECK( !ios_vm_host_range_wanted( 0, IOS_HOST_RANGE_MIN - 0x10000 ) );
    CHECK( !ios_vm_host_range_wanted( 1, 0x100000000ull ) );   /* a 32-bit process */
    CHECK( ios_vm_host_floor( IOS_PROBE_OK, LO ) == LO );
    CHECK( ios_vm_host_floor( IOS_PROBE_REFUSED, LO ) == IOS_VM_BAND_START );
    CHECK( ios_vm_host_floor( IOS_PROBE_NO_RANGE, LO ) == IOS_VM_BAND_START );
    CHECK( ios_vm_host_floor( IOS_PROBE_NO_MAP, LO ) == IOS_VM_BAND_START );
    CHECK( ios_vm_host_floor( IOS_PROBE_NOT_RUN, LO ) == IOS_VM_BAND_START );
    CHECK( ios_vm_host_floor( IOS_PROBE_REFUSED, 0x7100000000ull ) == 0x7100000000ull );
}

static void test_host_format(void)
{
    struct ios_vm_scan scan;
    struct hm_map m;
    struct ios_vm_range *r;
    char line[1000], small[40];

    hm_device( &m );
    CHECK( !ios_vm_scan( LO, HI, GB1, GB1, hm_region, &m, &scan ) );
    r = (struct ios_vm_range *)find_range( scan.used, scan.used_count, 0x180000000ull );
    CHECK( r != NULL );
    if (r)
    {
        r->tag = 32;
        r->share = 2;
    }
    ios_format_host_map( line, sizeof(line), &scan, 6, 6 );
    CHECK_STR( line, "free 0x300000000-0x7000000000 (436.0 GB), 0x7110000000-0x7ff0000000 (59.5 GB), "
               "0x7058000000-0x7100000000 (2.6 GB); mapped 0x180000000-0x300000000 prot 1 tag 32 sm 2 "
               "(6.0 GB, 2 regions), 0x7000000000-0x7058000000 prot 0 tag ? (1.4 GB, 1 region); "
               "499.1 GB free in all" );

    /* the failure line's part: the 4 largest free ranges, ties the lower first */
    CHECK( !ios_vm_scan( LO, HI, 0x10000, UINT64_MAX, hm_region, &m, &scan ) );
    ios_format_host_map( line, sizeof(line), &scan, 4, 0 );
    CHECK_STR( line, "free 0x300000000-0x7000000000 (436.0 GB), 0x7110000000-0x7ff0000000 (59.5 GB), "
               "0x7058000000-0x7100000000 (2.6 GB), 0x120000000-0x140000000 (0.5 GB); 499.1 GB free in all" );

    /* nothing free */
    memset( &m, 0, sizeof(m) );
    hm_add( &m, 0x100000000ull, HI, 3 );
    CHECK( !ios_vm_scan( LO, HI, GB1, UINT64_MAX, hm_region, &m, &scan ) );
    ios_format_host_map( line, sizeof(line), &scan, 4, 4 );
    CHECK_STR( line, "free none; mapped none; 0.0 GB free in all" );

    /* a short buffer: cut, still a string */
    hm_device( &m );
    CHECK( !ios_vm_scan( LO, HI, GB1, GB1, hm_region, &m, &scan ) );
    memset( small, 'x', sizeof(small) );
    ios_format_host_map( small, sizeof(small), &scan, 6, 6 );
    CHECK( strlen( small ) == sizeof(small) - 1 && !strncmp( small, "free 0x300000000-", 17 ) );

    /* the probe */
    ios_format_probe( line, sizeof(line), IOS_PROBE_OK, 0x6fc0000000ull, 0 );
    CHECK_STR( line, "probe below 0x7000000000: 0x6fc0000000 1 GB -> KERN_SUCCESS (released)" );
    ios_format_probe( line, sizeof(line), IOS_PROBE_REFUSED, 0x6fc0000000ull, 1 );
    CHECK_STR( line, "probe below 0x7000000000: 0x6fc0000000 1 GB -> KERN_INVALID_ADDRESS; ranges below unused" );
    ios_format_probe( line, sizeof(line), IOS_PROBE_REFUSED, 0x6fc0000000ull, 3 );
    CHECK_STR( line, "probe below 0x7000000000: 0x6fc0000000 1 GB -> KERN_NO_SPACE; ranges below unused" );
    ios_format_probe( line, sizeof(line), IOS_PROBE_REFUSED, 0x6fc0000000ull, 17 );
    CHECK_STR( line, "probe below 0x7000000000: 0x6fc0000000 1 GB -> kr 17; ranges below unused" );
    ios_format_probe( line, sizeof(line), IOS_PROBE_NO_RANGE, 0, 0 );
    CHECK_STR( line, "probe below 0x7000000000: no free 1 GB range; ranges below unused" );
    ios_format_probe( line, sizeof(line), IOS_PROBE_NO_MAP, 0, 0 );
    CHECK_STR( line, "probe below 0x7000000000: no host map; ranges below unused" );
    CHECK( !strcmp( ios_kr_name( 0 ), "KERN_SUCCESS" ) && !strcmp( ios_kr_name( 5 ), "KERN_FAILURE" ) );
    CHECK( !strcmp( ios_kr_name( 8 ), "KERN_NO_ACCESS" ) && ios_kr_name( 7 ) == NULL );
}

/* ---------- spec 09 item 17: the halving steer ---------- */

#define TENTH_GB(n) ((uint64_t)(n) * (1ull << 30) / 10)

/* one reservation as the wrappers make it: the steer first, then an allocator that grants what
 * fits in the free bytes; *steered says the steer refused it */
static uint32_t steer_reserve( struct ios_steer *s, uint64_t *free_bytes, uint64_t size, int eligible,
                               int enabled, int *steered )
{
    uint32_t status;

    *steered = ios_steer_refuse( s, enabled, eligible, size, *free_bytes );
    if (*steered) status = IOS_STATUS_NO_MEMORY;
    else if (size <= *free_bytes)
    {
        *free_bytes -= size;
        status = 0;
    }
    else status = IOS_STATUS_NO_MEMORY;
    ios_steer_note( s, eligible, 1, size, status );
    return status;
}

static void test_steer(void)
{
    static const uint64_t later[] = { TENTH_GB(5), GB1, GB1, 4 * GB1, 4 * GB1, 4 * GB1 };
    struct ios_steer s;
    uint64_t free_bytes;
    unsigned int i;
    int steered;
    char line[200];

    /* test build 115: 62.7 GB free; 16 GB ok, 64 GB fails, the 32 GB retry is refused (it would
     * take more than half of the 46.7 GB left), the 16 GB retry is granted, and the 14.5 GB the
     * program reserves later fits */
    memset( &s, 0, sizeof(s) );
    free_bytes = TENTH_GB(627);
    CHECK( steer_reserve( &s, &free_bytes, 16 * GB1, 1, 1, &steered ) == 0 && !steered );
    CHECK( steer_reserve( &s, &free_bytes, 64 * GB1, 1, 1, &steered ) == IOS_STATUS_NO_MEMORY && !steered );
    CHECK( s.expect == 32 * GB1 );
    /* virtual.c's pre-check before walking the host map: with 0 free bytes only the chain decides */
    CHECK( ios_steer_refuse( &s, 1, 1, 32 * GB1, 0 ) && !ios_steer_refuse( &s, 1, 1, 16 * GB1, 0 ) );
    CHECK( !ios_steer_refuse( &s, 0, 1, 32 * GB1, 0 ) && !ios_steer_refuse( &s, 1, 0, 32 * GB1, 0 ) );
    CHECK( steer_reserve( &s, &free_bytes, 32 * GB1, 1, 1, &steered ) == IOS_STATUS_NO_MEMORY && steered );
    CHECK( free_bytes == TENTH_GB(467) && s.expect == 16 * GB1 );
    CHECK( steer_reserve( &s, &free_bytes, 16 * GB1, 1, 1, &steered ) == 0 && !steered );
    CHECK( s.expect == 0 );
    for (i = 0; i < sizeof(later) / sizeof(later[0]); i++)
        CHECK( steer_reserve( &s, &free_bytes, later[i], 1, 1, &steered ) == 0 && !steered );
    CHECK( free_bytes == TENTH_GB(162) );

    /* switched off (the default since test build 116): the 32 GB retry is granted as before */
    memset( &s, 0, sizeof(s) );
    free_bytes = TENTH_GB(627);
    steer_reserve( &s, &free_bytes, 16 * GB1, 1, 0, &steered );
    steer_reserve( &s, &free_bytes, 64 * GB1, 1, 0, &steered );
    CHECK( steer_reserve( &s, &free_bytes, 32 * GB1, 1, 0, &steered ) == 0 && !steered );
    /* only PG_VM_STEER=1 turns it on */
    CHECK( ios_steer_enabled( "1" ) );
    CHECK( !ios_steer_enabled( NULL ) && !ios_steer_enabled( "" ) && !ios_steer_enabled( "0" ) );
    CHECK( !ios_steer_enabled( "11" ) && !ios_steer_enabled( "1 " ) && !ios_steer_enabled( "yes" ) );

    /* the chain goes on while each half takes more than half of what is free */
    memset( &s, 0, sizeof(s) );
    free_bytes = 30 * GB1;
    CHECK( steer_reserve( &s, &free_bytes, 64 * GB1, 1, 1, &steered ) && !steered );
    CHECK( steer_reserve( &s, &free_bytes, 32 * GB1, 1, 1, &steered ) && steered );    /* 32 > 15 */
    CHECK( steer_reserve( &s, &free_bytes, 16 * GB1, 1, 1, &steered ) && steered );    /* 16 > 15 */
    CHECK( steer_reserve( &s, &free_bytes, 8 * GB1, 1, 1, &steered ) == 0 && !steered );
    CHECK( free_bytes == 22 * GB1 );

    /* never under 8 GB: 12 GB fails, 6 GB is not refused; 16 GB fails, 8 GB may be */
    memset( &s, 0, sizeof(s) );
    free_bytes = 10 * GB1;
    steer_reserve( &s, &free_bytes, 12 * GB1, 1, 1, &steered );
    CHECK( s.expect == 6 * GB1 );
    CHECK( steer_reserve( &s, &free_bytes, 6 * GB1, 1, 1, &steered ) == 0 && !steered );
    free_bytes = 10 * GB1;
    steer_reserve( &s, &free_bytes, 16 * GB1, 1, 1, &steered );
    CHECK( steer_reserve( &s, &free_bytes, 8 * GB1, 1, 1, &steered ) && steered );      /* 8 > 5 */
    free_bytes = 20 * GB1;
    s.expect = 8 * GB1;
    CHECK( steer_reserve( &s, &free_bytes, 8 * GB1, 1, 1, &steered ) == 0 && !steered );  /* 8 = 10 */

    /* not eligible (an address, zero_bits, WoW64): never refused, and it ends the chain; nor
     * does a failure of it start one */
    memset( &s, 0, sizeof(s) );
    free_bytes = 40 * GB1;
    steer_reserve( &s, &free_bytes, 64 * GB1, 1, 1, &steered );
    CHECK( steer_reserve( &s, &free_bytes, 32 * GB1, 0, 1, &steered ) == 0 && !steered );
    CHECK( s.expect == 0 );
    steer_reserve( &s, &free_bytes, 64 * GB1, 0, 1, &steered );
    CHECK( s.expect == 0 );

    /* any other reservation in between ends the chain; a call without MEM_RESERVE doesn't */
    memset( &s, 0, sizeof(s) );
    free_bytes = 40 * GB1;
    steer_reserve( &s, &free_bytes, 64 * GB1, 1, 1, &steered );
    ios_steer_note( &s, 1, 0, 0x10000, 0 );          /* a commit */
    CHECK( s.expect == 32 * GB1 );
    steer_reserve( &s, &free_bytes, GB1, 1, 1, &steered );
    CHECK( s.expect == 0 );
    CHECK( steer_reserve( &s, &free_bytes, 32 * GB1, 1, 1, &steered ) == 0 && !steered );
    memset( &s, 0, sizeof(s) );
    free_bytes = 40 * GB1;
    steer_reserve( &s, &free_bytes, 64 * GB1, 1, 1, &steered );
    CHECK( steer_reserve( &s, &free_bytes, 31 * GB1, 1, 1, &steered ) == 0 && !steered );   /* not S/2 */
    CHECK( s.expect == 0 );

    /* only STATUS_NO_MEMORY starts a chain */
    memset( &s, 0, sizeof(s) );
    ios_steer_note( &s, 1, 1, 64 * GB1, 0xc000000d );
    CHECK( s.expect == 0 );

    /* the line */
    ios_steer_line( line, sizeof(line), 32 * GB1, TENTH_GB(467), TENTH_GB(459) );
    CHECK_STR( line, "[vm] reserve 0x800000000 refused so the program retries smaller (free 46.7 GB, largest 45.9 GB)" );
}

/* ---------- spec 09 item 16: the address space programs are told about ---------- */

static void test_space_queries(void)
{
    struct ios_query_log log;
    uint64_t total, avail, v[3];
    char line[300];
    int i, n;

    /* total: the boot walk's free bytes, never less than what is free now */
    ios_vm_space_figures( 0xff4000000ull, 0x80000000ull, &total, &avail );
    CHECK( total == 0xff4000000ull && avail == 0x80000000ull );
    ios_vm_space_figures( 0xff4000000ull, 0x1000000000ull, &total, &avail );
    CHECK( total == 0x1000000000ull && avail == 0x1000000000ull );
    ios_vm_space_figures( 0xff4000000ull, 0, &total, &avail );
    CHECK( total == 0xff4000000ull && avail == 0 );

    /* the 250 ms cache */
    CHECK( !ios_vm_cache_fresh( 1000, 0, IOS_SPACE_CACHE_MS ) );      /* never taken */
    CHECK( ios_vm_cache_fresh( 1000, 1000, IOS_SPACE_CACHE_MS ) );
    CHECK( ios_vm_cache_fresh( 1249, 1000, IOS_SPACE_CACHE_MS ) );
    CHECK( !ios_vm_cache_fresh( 1250, 1000, IOS_SPACE_CACHE_MS ) );
    CHECK( !ios_vm_cache_fresh( 999, 1000, IOS_SPACE_CACHE_MS ) );    /* a clock that went back */

    /* two lines per kind from distinct callers, ten in all */
    memset( &log, 0, sizeof(log) );
    CHECK( ios_query_log_due( &log, IOS_QUERY_BASIC, 0x7104900000ull ) );
    CHECK( !ios_query_log_due( &log, IOS_QUERY_BASIC, 0x7104900000ull ) );   /* same caller */
    CHECK( ios_query_log_due( &log, IOS_QUERY_BASIC, 0x7104900100ull ) );
    CHECK( !ios_query_log_due( &log, IOS_QUERY_BASIC, 0x7104900200ull ) );   /* third caller */
    CHECK( !ios_query_log_due( &log, IOS_QUERY_KINDS, 1 ) && !ios_query_log_due( &log, -1, 1 ) );
    for (i = n = 0; i < 40; i++) n += ios_query_log_due( &log, IOS_QUERY_PERFORMANCE + i % 3, 0x1000 + i );
    CHECK( n == 6 && log.lines == 8 );
    memset( &log, 0, sizeof(log) );
    for (i = n = 0; i < 40; i++) n += ios_query_log_due( &log, i % IOS_QUERY_KINDS, 0x2000 + i );
    CHECK( n == IOS_QUERY_LINES && log.lines == IOS_QUERY_LINES );

    /* the lines */
    v[0] = 0x10000; v[1] = 0x7fffffffffull; v[2] = 7655ull << 20;
    ios_query_line( line, sizeof(line), 17, IOS_QUERY_BASIC, v, "kernelbase.dll!GlobalMemoryStatusEx+0x5c" );
    CHECK_STR( line, "[vm] process 17 query SystemBasicInformation: lowest 0x10000, highest 0x7fffffffff, "
               "physical 7655 MB from kernelbase.dll!GlobalMemoryStatusEx+0x5c" );
    ios_query_line( line, sizeof(line), 17, IOS_QUERY_EMULATION_BASIC, v, NULL );
    CHECK_STR( line, "[vm] process 17 query SystemEmulationBasicInformation: lowest 0x10000, highest "
               "0x7fffffffff, physical 7655 MB from ?" );
    v[0] = 4270ull << 20; v[1] = (7655ull << 20) + 0x1000; v[2] = 3385ull << 20;
    ios_query_line( line, sizeof(line), 3, IOS_QUERY_PERFORMANCE, v, "kernelbase.dll+0x1234" );
    CHECK_STR( line, "[vm] process 3 query SystemPerformanceInformation: available 4270 MB, commit limit "
               "7655 MB, committed 3385 MB from kernelbase.dll+0x1234" );
    v[0] = 701ull << 20; v[1] = 0x7f00000000ull;
    ios_query_line( line, sizeof(line), 3, IOS_QUERY_VM_COUNTERS, v, "game.exe!main+0x10" );
    CHECK_STR( line, "[vm] process 3 query ProcessVmCounters: working set 701 MB, virtual size 520192 MB "
               "from game.exe!main+0x10" );
    v[0] = 0xff4000000ull; v[1] = 0x80000000ull;
    ios_query_line( line, sizeof(line), 3, IOS_QUERY_ADDRESS_SPACE, v, "kernelbase.dll!GlobalMemoryStatusEx+0x80" );
    CHECK_STR( line, "[vm] process 3 query address space (private class): total 63.8 GB, available 2.0 GB "
               "from kernelbase.dll!GlobalMemoryStatusEx+0x80" );
    ios_query_line( line, sizeof(line), 3, IOS_QUERY_KINDS, v, "x" );
    CHECK_STR( line, "" );
}

/* ---------- spec 09 round 6 item 8: physical memory ---------- */

static void test_mem_figures(void)
{
    struct ios_mem_figures f;
    const uint64_t mb = 1024 * 1024;

    /* the device of the log: hw.memsize 7655 MB, 3 GB left for the app */
    ios_mem_figures( 7655 * mb, 3072 * mb, 0x1000, &f );
    CHECK( f.total_pages == 7655 * 256 );                     /* bytes to 4 KB pages */
    CHECK( (uint64_t)f.total_pages * 0x1000 == 7655 * mb );   /* GlobalMemoryStatusEx's ullTotalPhys */
    CHECK( f.avail_pages == 3072 * 256 );
    CHECK( f.commit_limit == f.total_pages + 1 );             /* page file = physical (+ one page) */
    CHECK( f.committed == f.total_pages - f.avail_pages );
    CHECK( (uint64_t)f.total_pages * 0x1000 / 4 < 2048 * mb ); /* a JVM's quarter: under 2 GB, not 30 */

    /* available clamped to total; never more */
    ios_mem_figures( 4096 * mb, 6000 * mb, 0x1000, &f );
    CHECK( f.avail_pages == f.total_pages && f.committed == 0 );
    /* not known: all of it available; no hw.memsize: the app's share is the total */
    ios_mem_figures( 4096 * mb, 0, 0x1000, &f );
    CHECK( f.avail_pages == 4096 * 256 );
    ios_mem_figures( 0, 2048 * mb, 0x1000, &f );
    CHECK( f.total_pages == 2048 * 256 && f.avail_pages == 2048 * 256 );
    ios_mem_figures( 0, 0, 0x1000, &f );
    CHECK( f.total_pages == 1 && f.avail_pages == 1 && f.commit_limit == 2 );
    /* parts of a page are dropped; another page size */
    ios_mem_figures( 0x1fff, 0x1000, 0x1000, &f );
    CHECK( f.total_pages == 1 && f.avail_pages == 1 );
    ios_mem_figures( 8192 * mb, 1024 * mb, 0x4000, &f );
    CHECK( f.total_pages == 8192 * 64 && f.avail_pages == 1024 * 64 );
}

/* ---------- spec 09 round 7 item 9: a 32-bit stack grows through its guard page ---------- */

static void test_wow_stack_guard(void)
{
    /* the device log: guest window at 0x7100000000, the main 32-bit thread's stack reserved
     * 0x00000000-0x00030000 (guest), committed down to 0x28000; fault at host 0x7100027f18 */
    const uint64_t base = 0x7100000000ull, hp = 0x4000, guaranteed = 0x4000;
    const uint32_t g_start = 0x00000000 + 0x10000, g_limit = 0x00028000, g_end = 0x00030000;
    uint64_t start = ios_wow_stack_host( g_start, base ), end = ios_wow_stack_host( g_end, base );
    uint64_t page = 0x7100027f18ull & ~(hp - 1);

    CHECK( start == 0x7100010000ull && end == 0x7100030000ull );
    CHECK( ios_wow_stack_host( g_limit, base ) == 0x7100028000ull );
    CHECK( ios_wow_stack_host( 0, base ) == 0 );
    /* the guard page one page below the committed part: the stack grows */
    CHECK( ios_stack_guard( page, start, end, guaranteed, hp ) == IOS_GUARD_GROW );
    /* the old comparison with the guest values never matched: a guard violation */
    CHECK( ios_stack_guard( page, g_start, g_end, guaranteed, hp ) == IOS_GUARD_NOT_STACK );
    /* below the guaranteed space: an overflow */
    CHECK( ios_stack_guard( start + hp, start, end, guaranteed, hp ) == IOS_GUARD_OVERFLOW );
    CHECK( ios_stack_guard( start + hp + guaranteed - hp, start, end, guaranteed, hp ) == IOS_GUARD_OVERFLOW );
    CHECK( ios_stack_guard( start + hp + guaranteed, start, end, guaranteed, hp ) == IOS_GUARD_GROW );
    /* a guard page outside every stack (a program's own PAGE_GUARD): a guard violation */
    CHECK( ios_stack_guard( base + 0x500000, start, end, guaranteed, hp ) == IOS_GUARD_NOT_STACK );
    CHECK( ios_stack_guard( start, start, end, guaranteed, hp ) == IOS_GUARD_NOT_STACK );
    CHECK( ios_stack_guard( end + hp, start, end, guaranteed, hp ) == IOS_GUARD_NOT_STACK );
    /* the stored limit is the guest value, not a truncated host pointer of another window */
    CHECK( ios_wow_stack_guest( page - hp, base ) == 0x00020000 );
    CHECK( ios_wow_stack_guest( 0x7180024000ull, 0x7180000000ull ) == 0x00024000 );
    /* no guest window: unchanged */
    CHECK( ios_wow_stack_host( 0x30000, 0 ) == 0x30000 && ios_wow_stack_guest( 0x24000, 0 ) == 0x24000 );
}

/* ---------- Part E5 ---------- */

static void test_laa(void)
{
    /* 4 GB for everybody, unless the image lacks the flag and PG_LAA=0 */
    CHECK( ios_wow_ceiling( 1, NULL ) == IOS_4G );
    CHECK( ios_wow_ceiling( 0, NULL ) == IOS_4G );
    CHECK( ios_wow_ceiling( 0, "1" ) == IOS_4G );
    CHECK( ios_wow_ceiling( 0, "0" ) == IOS_2G );
    CHECK( ios_wow_ceiling( 1, "0" ) == IOS_4G );

    /* the low 2 GB first only for an image without the flag that was given 4 GB */
    CHECK( ios_wow_lowfirst( 0, IOS_4G, NULL ) );
    CHECK( ios_wow_lowfirst( 0, IOS_4G, "1" ) );
    CHECK( !ios_wow_lowfirst( 0, IOS_4G, "0" ) );
    CHECK( !ios_wow_lowfirst( 1, IOS_4G, NULL ) );
    CHECK( !ios_wow_lowfirst( 0, IOS_2G, NULL ) );
}

/* ---------- Parts A1 and E4 ---------- */

static void test_translate(void)
{
    uint64_t low, high;

    /* 32-bit process: a guest limit goes into the window, at least 64 KB, capped by the ceiling */
    low = 0; high = 0x7fffffff;
    CHECK( !ios_vm_translate_limits( B, IOS_4G, &low, &high ) );
    CHECK( low == B + 0x10000 && high == B + 0x7fffffff );

    low = 0x20000; high = 0xffffffff;
    CHECK( !ios_vm_translate_limits( B, IOS_2G, &low, &high ) );
    CHECK( low == B + 0x20000 && high == B + 0x7fffffff );

    low = 0; high = 0xfffeffff;
    CHECK( !ios_vm_translate_limits( B, IOS_4G, &low, &high ) );
    CHECK( high == B + 0xfffeffff );

    /* a low limit above the capped high one can't be met */
    low = 0x90000000; high = 0xffffffff;
    CHECK( ios_vm_translate_limits( B, IOS_2G, &low, &high ) == -1 );

    /* no limit, or a host limit: unchanged */
    low = 0; high = 0;
    CHECK( !ios_vm_translate_limits( B, IOS_4G, &low, &high ) && low == 0 && high == 0 );
    low = 0; high = 0x7fffffffffffull;
    CHECK( !ios_vm_translate_limits( B, IOS_4G, &low, &high ) && high == 0x7fffffffffffull );

    /* 64-bit process: memory below 4 GB can't be had */
    low = 0; high = 0x7fffffff;
    CHECK( ios_vm_translate_limits( 0, IOS_4G, &low, &high ) == -1 );
    low = 0; high = 0xffffffff;
    CHECK( ios_vm_translate_limits( 0, IOS_4G, &low, &high ) == -1 );
    low = 0; high = 0x7fffffffffffull;
    CHECK( !ios_vm_translate_limits( 0, IOS_4G, &low, &high ) && high == 0x7fffffffffffull );
}

/* ---------- Part E2: the slot state machine ---------- */

struct fake
{
    int      threads[IOS_WIN_SLOTS];   /* threads left per slot */
    int      leave_on_alert;           /* alerting makes them leave */
    int      teardowns, reserves, alerts;
    int      reserve_fails;
    uint64_t next_base;
};

static struct ios_win_table table;

static int fake_threads_left( void *ctx, struct ios_win_slot *slot )
{
    struct fake *f = ctx;
    return f->threads[slot - table.slot] > 0;
}

static int fake_alert_and_wait( void *ctx, struct ios_win_slot *slot )
{
    struct fake *f = ctx;
    f->alerts++;
    if (f->leave_on_alert) f->threads[slot - table.slot] = 0;
    return f->threads[slot - table.slot] > 0;
}

static int fake_teardown( void *ctx, struct ios_win_slot *slot )
{
    struct fake *f = ctx;
    f->teardowns++;
    return 0;
}

static int fake_reserve( void *ctx, struct ios_win_slot *slot )
{
    struct fake *f = ctx;
    if (f->reserve_fails) return -1;
    f->reserves++;
    slot->base = f->next_base;
    f->next_base += IOS_4G * 2;
    return 0;
}

static void fake_log( void *ctx, const char *what, const struct ios_win_slot *slot )
{
}

static void test_slots(void)
{
    struct fake f = { .next_base = B };
    struct ios_win_ops ops = { &f, fake_threads_left, fake_alert_and_wait, fake_teardown, fake_reserve, fake_log };
    /* only their addresses are used: owners and PEBs */
    static int p1, p2, p3, p4, peb1, peb2, peb3, peb4;
    int i;

    memset( &table, 0, sizeof(table) );

    /* reserve: a new reservation, RESERVED for its owner until bound */
    CHECK( (i = ios_win_take( &table, &ops, &p1 )) == 0 );
    CHECK( table.slot[0].state == IOS_WIN_RESERVED && table.slot[0].base == B && f.reserves == 1 );
    CHECK( ios_win_base_for_peb( &table, &peb1 ) == 0 );           /* not bound yet */

    /* bind */
    CHECK( ios_win_bind( &table, &p1, &peb1 ) == 0 );
    CHECK( table.slot[0].state == IOS_WIN_BOUND );
    CHECK( ios_win_base_for_peb( &table, &peb1 ) == B );
    CHECK( ios_win_bind( &table, &p1, &peb1 ) == -1 );             /* nothing left to bind */

    /* a second process gets a second window */
    CHECK( ios_win_take( &table, &ops, &p2 ) == 1 );
    CHECK( ios_win_bind( &table, &p2, &peb2 ) == 1 );
    CHECK( ios_win_base_for_peb( &table, &peb2 ) == B + 2 * IOS_4G );

    /* release: stops resolving at once, kept until a slot is needed */
    CHECK( ios_win_release( &table, &p1 ) == 0 );
    CHECK( table.slot[0].state == IOS_WIN_RELEASED );
    CHECK( ios_win_base_for_peb( &table, &peb1 ) == 0 );
    CHECK( f.teardowns == 0 );
    CHECK( ios_win_release( &table, &p1 ) == -1 );

    /* teardown only with no threads left: a released window without threads is reused */
    CHECK( ios_win_take( &table, &ops, &p3 ) == 0 );
    CHECK( f.teardowns == 1 && f.alerts == 0 && f.reserves == 2 );
    CHECK( table.slot[0].owner == &p3 && table.slot[0].state == IOS_WIN_RESERVED );
    CHECK( ios_win_bind( &table, &p3, &peb3 ) == 0 );

    /* threads left that leave when alerted: torn down after the alert */
    CHECK( ios_win_release( &table, &p3 ) == 0 );
    f.threads[0] = 1;
    f.leave_on_alert = 1;
    CHECK( ios_win_take( &table, &ops, &p4 ) == 0 );
    CHECK( f.alerts == 1 && f.teardowns == 2 );
    CHECK( ios_win_bind( &table, &p4, &peb4 ) == 0 );

    /* threads that stay: abandoned, another slot is used */
    CHECK( ios_win_release( &table, &p4 ) == 0 );
    f.threads[0] = 1;
    f.leave_on_alert = 0;
    CHECK( ios_win_take( &table, &ops, &p1 ) == 2 );
    CHECK( table.slot[0].state == IOS_WIN_ABANDONED );
    CHECK( f.alerts == 2 && f.teardowns == 2 && f.reserves == 3 );
    /* an abandoned window is never reused */
    CHECK( ios_win_bind( &table, &p1, &peb1 ) == 2 );
    CHECK( ios_win_release( &table, &p1 ) == 2 );
    CHECK( ios_win_take( &table, &ops, &p3 ) == 2 );               /* slot 2, not slot 0 */
    CHECK( table.slot[0].state == IOS_WIN_ABANDONED );

    /* a process that stops being 32-bit abandons its window (Part E8) */
    CHECK( ios_win_abandon_owner( &table, &p3 ) == 2 );
    CHECK( table.slot[2].state == IOS_WIN_ABANDONED );
    CHECK( ios_win_take( &table, &ops, &p4 ) == 3 );

    /* a FREE pre-reservation (the 32-bit main program, Part E1) is taken first */
    memset( &table, 0, sizeof(table) );
    table.slot[0].state = IOS_WIN_FREE;
    table.slot[0].base = B;
    f.reserves = 0;
    CHECK( ios_win_take( &table, &ops, &p1 ) == 0 && f.reserves == 0 );

    /* no address space: -1 */
    f.reserve_fails = 1;
    CHECK( ios_win_take( &table, &ops, &p2 ) == -1 );

    /* every slot in use: -1 */
    memset( &table, 0, sizeof(table) );
    f.reserve_fails = 0;
    for (i = 0; i < IOS_WIN_SLOTS; i++) CHECK( ios_win_take( &table, &ops, &table.slot[i] ) == i );
    CHECK( ios_win_take( &table, &ops, &p1 ) == -1 );
}

/* ---------- Part D: the exe window ---------- */

static void test_exewin(void)
{
    struct ios_exewin w;
    uint64_t base, size;
    static int a, b;   /* owners: only their addresses are used */

    CHECK( !ios_exewin_parse( "140000000:8000000", &w ) );
    CHECK( w.base == 0x140000000ull && w.size == 0x8000000ull && !w.owner );
    CHECK( !ios_exewin_parse( "14000C000:800A000", &w ) && w.base == 0x14000c000ull && w.size == 0x800a000ull );
    /* hex digits only, as the app writes them: no 0x, sign or spaces */
    CHECK( ios_exewin_parse( "0x140000000:8000000", &w ) == -1 );
    CHECK( ios_exewin_parse( "140000000:0x8000000", &w ) == -1 );
    CHECK( ios_exewin_parse( " 140000000:8000000", &w ) == -1 );
    CHECK( ios_exewin_parse( "140000000: 8000000", &w ) == -1 );
    CHECK( ios_exewin_parse( "+140000000:8000000", &w ) == -1 );
    CHECK( ios_exewin_parse( "140000000:8000000 ", &w ) == -1 );
    CHECK( ios_exewin_parse( "10000000000000000:1000", &w ) == -1 );   /* 17 digits */
    CHECK( ios_exewin_parse( "ffffffffffff0000:20000", &w ) == -1 );   /* wraps */
    CHECK( ios_exewin_parse( "140000000", &w ) == -1 );
    CHECK( ios_exewin_parse( "140000000:", &w ) == -1 );
    CHECK( ios_exewin_parse( "140000000:0", &w ) == -1 );
    CHECK( ios_exewin_parse( "", &w ) == -1 && w.size == 0 );
    CHECK( ios_exewin_parse( NULL, &w ) == -1 );

    CHECK( !ios_exewin_parse( "140000000:8000000", &w ) );
    CHECK( ios_exewin_fits( &w, 0x140000000ull, 0x8000000ull ) );
    CHECK( !ios_exewin_fits( &w, 0x140000000ull, 0x8000001ull ) );
    CHECK( !ios_exewin_fits( &w, 0x13fff0000ull, 0x1000ull ) );
    CHECK( !ios_exewin_fits( &w, 0x148000000ull, 0x1000ull ) );

    /* the claim is in host pages: 0x1234567 bytes become 0x1238000 */
    CHECK( !ios_exewin_claim( &w, &a, 0x140000000ull, 0x1234567ull, HOST_PAGE ) );
    CHECK( w.owner == &a && w.claim_size == 0x1238000ull );
    CHECK( ios_exewin_confirm( &w, &a, 0x140000000ull, 0x1234567ull, HOST_PAGE ) );
    CHECK( ios_exewin_confirm( &w, &a, 0x140000000ull, 0x1238000ull, HOST_PAGE ) );
    CHECK( !ios_exewin_confirm( &w, &a, 0x140000000ull, 0x1238001ull, HOST_PAGE ) );
    CHECK( !ios_exewin_confirm( &w, &b, 0x140000000ull, 0x1234567ull, HOST_PAGE ) );

    /* one occupant at a time */
    CHECK( ios_exewin_claim( &w, &b, 0x140000000ull, 0x1000ull, HOST_PAGE ) == -1 );
    CHECK( !ios_exewin_retire( &w, &b, &base, &size ) );
    CHECK( ios_exewin_retire( &w, &a, &base, &size ) == 1 );
    CHECK( base == 0x140000000ull && size == 0x1238000ull && !w.owner );
    CHECK( !ios_exewin_retire( &w, &a, &base, &size ) );

    /* the next program can claim it at once */
    CHECK( !ios_exewin_claim( &w, &b, 0x140000000ull, 0x1000ull, HOST_PAGE ) );
    CHECK( w.claim_size == HOST_PAGE );
    CHECK( ios_exewin_retire( &w, &b, &base, &size ) == 1 );

    /* a base that isn't host-page aligned, or a rounded size that doesn't fit, isn't claimed */
    CHECK( ios_exewin_claim( &w, &a, 0x140001000ull, 0x1000ull, HOST_PAGE ) == -1 );
    CHECK( ios_exewin_claim( &w, &a, 0x147ffc000ull, 0x4001ull, HOST_PAGE ) == -1 );
    CHECK( !ios_exewin_claim( &w, &a, 0x147ffc000ull, 0x4000ull, HOST_PAGE ) );

    /* no window: nothing claimed */
    memset( &w, 0, sizeof(w) );
    CHECK( ios_exewin_claim( &w, &a, 0x140000000ull, 0x1000ull, HOST_PAGE ) == -1 );
}

/* ---------- clarification 12: the exe window as several kernel regions ---------- */

#define MB128  0x8000000ull

struct fake_region { uint64_t start, size; int protection; };

struct fake_regions
{
    const struct fake_region *list;   /* sorted, not overlapping */
    unsigned int count, queries;
};

/* vm_region_64's rule: the region holding *addr, else the next one above it, else
 * KERN_INVALID_ADDRESS (1) */
static int fake_region_query( void *ctx, uint64_t *addr, uint64_t *size, int *protection )
{
    struct fake_regions *f = ctx;
    unsigned int i;

    f->queries++;
    for (i = 0; i < f->count; i++)
    {
        if (f->list[i].start + f->list[i].size <= *addr) continue;
        *addr = f->list[i].start;
        *size = f->list[i].size;
        *protection = f->list[i].protection;
        return 0;
    }
    return 1;
}

static int walk_regions( const struct fake_region *list, unsigned int count, uint64_t base,
                         uint64_t size, struct ios_exewin_walk *walk, char *line, size_t line_size )
{
    struct fake_regions f = { list, count, 0 };
    int ret = ios_exewin_walk( base, size, fake_region_query, &f, walk );

    ios_exewin_walk_describe( walk, line, line_size );
    return ret;
}

static void test_exewin_regions(void)
{
    static struct fake_region many[IOS_EXEWIN_MAX_REGIONS + 1];
    struct fake_region list[4];
    struct ios_exewin_walk walk;
    char line[256];
    unsigned int i;

    /* four adjacent 128 MB PROT_NONE regions: the 512 MB window of the device run */
    for (i = 0; i < 4; i++) list[i] = (struct fake_region){ 0x140000000ull + i * MB128, MB128, 0 };
    CHECK( !walk_regions( list, 4, 0x140000000ull, 4 * MB128, &walk, line, sizeof(line) ) );
    CHECK( walk.result == IOS_EXEWIN_WALK_OK && walk.regions == 4 );
    CHECK( walk.start == 0x140000000ull && walk.end == 0x160000000ull );
    CHECK_STR( line, "exe window check: kr 0, 4 regions 0x140000000-0x160000000, protection 0" );
    /* a smaller window inside them stops once it is covered */
    CHECK( !walk_regions( list, 4, 0x140000000ull, MB128 + 1, &walk, line, sizeof(line) ) );
    CHECK( walk.regions == 2 && walk.end == 0x150000000ull );

    /* one region: the 128 MB window of before, and a window starting inside a larger region */
    CHECK( !walk_regions( list, 1, 0x140000000ull, MB128, &walk, line, sizeof(line) ) );
    CHECK_STR( line, "exe window check: kr 0, 1 regions 0x140000000-0x148000000, protection 0" );
    CHECK( !walk_regions( list, 1, 0x144000000ull, 0x4000000ull, &walk, line, sizeof(line) ) );
    CHECK( walk.regions == 1 && walk.start == 0x140000000ull );

    /* a gap between two regions */
    list[1].start += 0x4000;
    CHECK( walk_regions( list, 4, 0x140000000ull, 4 * MB128, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_GAP && walk.regions == 1 && walk.end == 0x148000000ull );
    CHECK_STR( line, "exe window check: kr 0, 1 regions 0x140000000-0x148000000, protection 0; "
               "refused: a gap at 0x148000000 (next region 0x148004000-0x150004000)" );
    list[1].start -= 0x4000;
    /* a first region starting above the base is a gap too */
    CHECK( walk_regions( list, 4, 0x13fffc000ull, 4 * MB128, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_GAP && walk.regions == 0 );

    /* one region with read access (VM_PROT_READ is 1) */
    list[0].protection = 1;
    CHECK( walk_regions( list, 1, 0x140000000ull, MB128, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_PROTECTION && walk.regions == 0 && walk.protection == 1 );
    CHECK_STR( line, "exe window check: kr 0, 0 regions 0x140000000-0x140000000, protection 1; "
               "refused: region 0x140000000-0x148000000 has protection 1" );
    /* and a later one */
    list[0].protection = 0;
    list[2].protection = 3;
    CHECK( walk_regions( list, 4, 0x140000000ull, 4 * MB128, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_PROTECTION && walk.regions == 2 && walk.protection == 3 );
    list[2].protection = 0;

    /* the list ends short of base + size: the next query finds nothing */
    CHECK( walk_regions( list, 3, 0x140000000ull, 4 * MB128, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_QUERY_FAILED && walk.kr == 1 && walk.regions == 3 );
    CHECK_STR( line, "exe window check: kr 1, 3 regions 0x140000000-0x158000000, protection -1; "
               "refused: vm_region_64 failed at 0x158000000" );
    /* no region at all */
    CHECK( walk_regions( list, 0, 0x140000000ull, MB128, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_QUERY_FAILED && walk.regions == 0 );

    /* 65 regions: refused; 64 are still accepted */
    for (i = 0; i <= IOS_EXEWIN_MAX_REGIONS; i++)
        many[i] = (struct fake_region){ 0x140000000ull + i * HOST_PAGE, HOST_PAGE, 0 };
    CHECK( walk_regions( many, IOS_EXEWIN_MAX_REGIONS + 1, 0x140000000ull,
                         (IOS_EXEWIN_MAX_REGIONS + 1) * HOST_PAGE, &walk, line, sizeof(line) ) == -1 );
    CHECK( walk.result == IOS_EXEWIN_WALK_TOO_MANY && walk.regions == IOS_EXEWIN_MAX_REGIONS );
    CHECK_STR( line, "exe window check: kr 0, 64 regions 0x140000000-0x140100000, protection 0; "
               "refused: more than 64 regions" );
    CHECK( !walk_regions( many, IOS_EXEWIN_MAX_REGIONS + 1, 0x140000000ull,
                          IOS_EXEWIN_MAX_REGIONS * HOST_PAGE, &walk, line, sizeof(line) ) );
    CHECK( walk.regions == IOS_EXEWIN_MAX_REGIONS );

    /* the line fits a small buffer without overflowing */
    walk_regions( list, 4, 0x140000000ull, 4 * MB128, &walk, line, 20 );
    CHECK( strlen( line ) == 19 );
}

/* ---------- Part C ---------- */

static void test_dylib(void)
{
    char buf[256];

    CHECK_STR( ios_dylib_dir( 0x8664, "/app/pe", "/app/pe64" ), "/app/pe" );
    CHECK_STR( ios_dylib_dir( 0xaa64, "/app/pe", "/app/pe64" ), "/app/pe64" );
    CHECK( ios_dylib_dir( 0x014c, "/app/pe", "/app/pe64" ) == NULL );   /* i386: never */
    CHECK( ios_dylib_dir( 0x8664, NULL, "/app/pe64" ) == NULL );
    CHECK( ios_dylib_dir( 0x8664, "", "/app/pe64" ) == NULL );
    CHECK( ios_dylib_dir( 0xaa64, "/app/pe", NULL ) == NULL );

    CHECK( !ios_dylib_path( "/app/pe", "\\??\\C:\\windows\\system32\\NTDLL.dll", buf, sizeof(buf) ) );
    CHECK_STR( buf, "/app/pe/libntdll.dll.dylib" );
    CHECK( !ios_dylib_path( "/app/pe", "/x/y/XtaJit64.DLL", buf, sizeof(buf) ) );
    CHECK_STR( buf, "/app/pe/libxtajit64.dll.dylib" );
    CHECK( ios_dylib_path( "/app/pe", "C:\\windows\\", buf, sizeof(buf) ) == -1 );
    CHECK( ios_dylib_path( "/app/pe", "kernel32.dll", buf, 20 ) == -1 );
    CHECK( ios_dylib_path( NULL, "kernel32.dll", buf, sizeof(buf) ) == -1 );
}

/* ---------- Part B ---------- */

static void test_exec(void)
{
    int strip;

    /* signed code: a successful no-op */
    CHECK( ios_vm_exec_prot( IOS_PLACE_IMAGE_CODE, 5, &strip ) == -1 && !strip );
    CHECK( ios_vm_exec_prot( IOS_PLACE_IMAGE_CODE, 3, &strip ) == -1 );
    /* signed data: without PROT_EXEC */
    CHECK( ios_vm_exec_prot( IOS_PLACE_IMAGE_DATA, 7, &strip ) == 3 && strip );
    CHECK( ios_vm_exec_prot( IOS_PLACE_IMAGE_DATA, 1, &strip ) == 1 && !strip );
    /* guest window: x86 code is data; execute alone becomes readable */
    CHECK( ios_vm_exec_prot( IOS_PLACE_GUEST, 5, &strip ) == 1 );
    CHECK( ios_vm_exec_prot( IOS_PLACE_GUEST, 4, &strip ) == 1 );
    CHECK( ios_vm_exec_prot( IOS_PLACE_GUEST, 7, &strip ) == 3 );
    CHECK( ios_vm_exec_prot( IOS_PLACE_GUEST, 0, &strip ) == 0 );
    /* elsewhere: without PROT_EXEC, and reported for the log */
    CHECK( ios_vm_exec_prot( IOS_PLACE_OTHER, 5, &strip ) == 1 && strip );
    CHECK( ios_vm_exec_prot( IOS_PLACE_OTHER, 3, &strip ) == 3 && !strip );
}

/* ---------- clarification 1: low windows ---------- */

static void test_lowwin(void)
{
    static int peb1, peb2;   /* PEBs: only their addresses are used */

    ios_lowwin_reset();
    CHECK( !ios_lowwin_add( 0x7ffe0000, 0x1000, 0x280000000ull, NULL ) );          /* shared data */
    CHECK( !ios_lowwin_add( 0x400000, 0x200000, 0x300000000ull, &peb1 ) );         /* two programs */
    CHECK( !ios_lowwin_add( 0x400000, 0x100000, 0x310000000ull, &peb2 ) );         /* at 0x400000 */

    /* the shared data page for everybody */
    CHECK( ios_lowwin_lookup( 0x7ffe0014, &peb1 ) == 0x280000014ull );
    CHECK( ios_lowwin_lookup( 0x7ffe0014, &peb2 ) == 0x280000014ull );
    CHECK( ios_lowwin_lookup( 0x7ffe0014, NULL ) == 0x280000014ull );
    CHECK( ios_lowwin_lookup( 0x7ffe1000, &peb1 ) == 0 );

    /* each process its own image */
    CHECK( ios_lowwin_lookup( 0x401000, &peb1 ) == 0x300001000ull );
    CHECK( ios_lowwin_lookup( 0x401000, &peb2 ) == 0x310001000ull );
    CHECK( ios_lowwin_lookup( 0x550000, &peb1 ) == 0x300150000ull );
    CHECK( ios_lowwin_lookup( 0x550000, &peb2 ) == 0 );               /* beyond peb2's image */
    CHECK( ios_lowwin_lookup( 0x401000, (void *)&checks ) == 0 );     /* another process: none */
    CHECK( ios_lowwin_lookup( 0x401000, NULL ) != 0 );                /* no PEB known: any */

    /* a process's windows go when it ends; the shared one stays */
    ios_lowwin_remove_owner( &peb1 );
    CHECK( ios_lowwin_lookup( 0x401000, &peb1 ) == 0 );
    CHECK( ios_lowwin_lookup( 0x401000, &peb2 ) == 0x310001000ull );
    CHECK( ios_lowwin_lookup( 0x7ffe0000, &peb1 ) == 0x280000000ull );
    ios_lowwin_remove_owner( NULL );                                  /* never the shared ones */
    CHECK( ios_lowwin_lookup( 0x7ffe0000, NULL ) == 0x280000000ull );

    /* full table */
    ios_lowwin_reset();
    for (int i = 0; i < IOS_LOWWIN_SLOTS; i++) CHECK( !ios_lowwin_add( 0x10000ull * (i + 1), 0x1000, 0x400000000ull, &peb1 ) );
    CHECK( ios_lowwin_add( 0x7ffe0000, 0x1000, 0x280000000ull, NULL ) == -1 );
    ios_lowwin_reset();
}

/* readers never see a half-written window while a writer keeps reusing the same slot for two
 * different windows: {0x400000, 4 KB, 0x500000000} and {0x400000, 8 KB, 0x600000000}. At
 * 0x401800 only the second covers the address, so a torn read (8 KB with the first's real
 * address) gives 0x500001800. */
#define ROUNDS 20000

static _Atomic int stop_readers;
static _Atomic int bad_reads;

static void *reader( void *arg )
{
    while (!atomic_load( &stop_readers ))
    {
        uint64_t real = ios_lowwin_lookup( 0x401800, arg );
        if (real && real != 0x600001800ull) atomic_fetch_add( &bad_reads, 1 );
        real = ios_lowwin_lookup( 0x400010, arg );
        if (real && real != 0x500000010ull && real != 0x600000010ull) atomic_fetch_add( &bad_reads, 1 );
        real = ios_lowwin_lookup( 0x7ffe0008, arg );
        if (real != 0x280000008ull) atomic_fetch_add( &bad_reads, 1 );
    }
    return NULL;
}

static void test_lowwin_threads(void)
{
    pthread_t threads[4];
    static int peb;   /* a PEB: only its address is used */
    int i;

    ios_lowwin_reset();
    ios_lowwin_add( 0x7ffe0000, 0x1000, 0x280000000ull, NULL );
    for (i = 0; i < 4; i++) pthread_create( &threads[i], NULL, reader, &peb );
    for (i = 0; i < ROUNDS; i++)
    {
        if (i & 1) ios_lowwin_add( 0x400000, 0x2000, 0x600000000ull, &peb );
        else ios_lowwin_add( 0x400000, 0x1000, 0x500000000ull, &peb );
        ios_lowwin_remove_owner( &peb );
    }
    atomic_store( &stop_readers, 1 );
    for (i = 0; i < 4; i++) pthread_join( threads[i], NULL );
    CHECK( atomic_load( &bad_reads ) == 0 );
    ios_lowwin_reset();
}

/* clarification 4 (spec 18 Part B1): finding ntdll's ios_teb_tsd_offset in a synthetic image */
static void pe_put32( unsigned char *p, uint32_t v )
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static void build_pe( unsigned char *img, int pe32plus )
{
    unsigned int dir = 0x80 + 24 + (pe32plus ? 112 : 96);

    memset( img, 0, 0x1000 );
    img[0] = 'M'; img[1] = 'Z';
    pe_put32( img + 0x3c, 0x80 );
    img[0x80] = 'P'; img[0x81] = 'E';
    img[0x80 + 24] = 0x0b; img[0x80 + 25] = pe32plus ? 0x02 : 0x01;
    pe_put32( img + dir, 0x400 );       /* export directory */
    pe_put32( img + dir + 4, 0x100 );
    pe_put32( img + 0x400 + 24, 2 );    /* NumberOfNames */
    pe_put32( img + 0x400 + 28, 0x500 );/* AddressOfFunctions */
    pe_put32( img + 0x400 + 32, 0x520 );/* AddressOfNames */
    pe_put32( img + 0x400 + 36, 0x540 );/* AddressOfNameOrdinals */
    pe_put32( img + 0x500, 0x800 );     /* function 0 */
    pe_put32( img + 0x504, 0x900 );     /* function 1 */
    pe_put32( img + 0x520, 0x600 );     /* name 0 */
    pe_put32( img + 0x524, 0x620 );     /* name 1 */
    img[0x540] = 1; img[0x542] = 0;     /* name 0 -> ordinal 1, name 1 -> ordinal 0 */
    strcpy( (char *)img + 0x600, "ios_teb_tsd_offset" );
    strcpy( (char *)img + 0x620, "RtlWow64SuspendThread" );
}

/* spec 09 item 16: the export at or below an address, for the caller of a memory query */
static void test_pe_nearest_export(void)
{
    static unsigned char img[0x1000];
    char name[64];
    uint32_t off = 0;

    build_pe( img, 1 );
    pe_put32( img + 0x400 + 20, 2 );    /* NumberOfFunctions */
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0x850, name, sizeof(name), &off ) );
    CHECK_STR( name, "RtlWow64SuspendThread" );
    CHECK( off == 0x50 );
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0x900, name, sizeof(name), &off ) );
    CHECK_STR( name, "ios_teb_tsd_offset" );
    CHECK( off == 0 );
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0xf00, name, sizeof(name), &off ) && off == 0x600 );
    CHECK( !ios_pe_nearest_export( img, sizeof(img), 0x7ff, name, sizeof(name), &off ) );   /* below all */
    build_pe( img, 0 );                 /* PE32 */
    pe_put32( img + 0x400 + 20, 2 );
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0x904, name, sizeof(name), &off ) && off == 4 );

    /* a short buffer cuts the name */
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0x904, name, 8, &off ) );
    CHECK_STR( name, "ios_teb" );

    /* broken images: an ordinal past NumberOfFunctions, a name past the end, a forwarder */
    build_pe( img, 1 );
    pe_put32( img + 0x400 + 20, 1 );    /* only function 0 (0x800) */
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0x950, name, sizeof(name), &off ) );
    CHECK_STR( name, "RtlWow64SuspendThread" );   /* the name for ordinal 1 is left out */
    pe_put32( img + 0x400 + 20, 2 );
    pe_put32( img + 0x524, 0x2000 );    /* name 1 outside the image */
    CHECK( !ios_pe_nearest_export( img, sizeof(img), 0x850, name, sizeof(name), &off ) );
    build_pe( img, 1 );
    pe_put32( img + 0x400 + 20, 2 );
    pe_put32( img + 0x504, 0x420 );     /* function 1 inside the export directory: a forwarder */
    CHECK( ios_pe_nearest_export( img, sizeof(img), 0x850, name, sizeof(name), &off ) );
    CHECK_STR( name, "RtlWow64SuspendThread" );
    CHECK( !ios_pe_nearest_export( img, 0x480, 0x850, name, sizeof(name), &off ) );   /* cut image */
    CHECK( !ios_pe_nearest_export( NULL, sizeof(img), 0x850, name, sizeof(name), &off ) );
    img[0] = 'X';
    CHECK( !ios_pe_nearest_export( img, sizeof(img), 0x850, name, sizeof(name), &off ) );
}

static void test_pe_export(void)
{
    static unsigned char img[0x1000];

    build_pe( img, 1 );
    CHECK( ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) == img + 0x900 );
    CHECK( ios_pe_find_export( img, sizeof(img), "RtlWow64SuspendThread" ) == img + 0x800 );
    CHECK( !ios_pe_find_export( img, sizeof(img), "ios_teb_tsd" ) );
    CHECK( !ios_pe_find_export( img, sizeof(img), "missing" ) );
    build_pe( img, 0 );
    CHECK( ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) == img + 0x900 );

    /* bounds and format failures */
    build_pe( img, 1 );
    CHECK( !ios_pe_find_export( img, 0x480, "ios_teb_tsd_offset" ) );    /* exports past the end */
    CHECK( !ios_pe_find_export( NULL, sizeof(img), "ios_teb_tsd_offset" ) );
    pe_put32( img + 0x504, 0x2000 );                                     /* function outside */
    CHECK( !ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) );
    pe_put32( img + 0x504, 0x410 );                                      /* forwarder */
    CHECK( !ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) );
    build_pe( img, 1 );
    img[0] = 'X';
    CHECK( !ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) );
    build_pe( img, 1 );
    pe_put32( img + 0x3c, 0xff0 );
    CHECK( !ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) );
    build_pe( img, 1 );
    pe_put32( img + 0x400 + 24, 0x40000000 );                            /* absurd name count */
    CHECK( !ios_pe_find_export( img, sizeof(img), "ios_teb_tsd_offset" ) );
}

/* ---------- clarification 9: only our builtins take their dylib (public-18 device run) ----------
 * The four cases of the clarification. "marked": the server found Wine's builtin signature;
 * "as builtin": the unix loader loads it from the bundle's farm; the path is where the PE
 * loader found the file. Only the file decides, never a size. */
static void test_native_copy(void)
{
    /* clarification 9, images without native ARM code (plain x64: 0x8664, no ARM64EC metadata) */
    /* a builtin-marked image that has a dylib */
    CHECK( ios_image_takes_dylib( 1, 0, 0x8664, 0 ) );
    /* an unmarked same-named file outside the system directories (Microsoft's
     * D3DCompiler_47.dll in the game's folder): mapped from its file */
    CHECK( !ios_image_takes_dylib( 0, 0, 0x8664, 0 ) );
    /* a marked file in the game folder (a copied builtin): the dylib */
    CHECK( ios_image_takes_dylib( 1, 0, 0x8664, 0 ) );
    /* an unmarked file in system32 (a user replaced a builtin): its file */
    CHECK( !ios_image_takes_dylib( 0, 0, 0x8664, 0 ) );
    /* the unix loader's own builtins from the bundle's farms (ntdll, apisets): the dylib */
    CHECK( ios_image_takes_dylib( 0, 1, 0x8664, 0 ) );
    CHECK( ios_image_takes_dylib( 1, 1, 0x8664, 0 ) );

    /* clarification 9a (public-20 device run: xtajit.dll and xtajit64.dll, our CPU modules
     * copied into system32 without a Wine marker, were mapped from their files and the app
     * died): native ARM code takes its dylib whatever its marker or path */
    /* an unmarked ARM64EC image (x64 machine with ARM64EC metadata) in system32 */
    CHECK( ios_image_takes_dylib( 0, 0, 0x8664, 1 ) );
    /* an unmarked ARM64 image (xtajit.dll), and an ARM64X one */
    CHECK( ios_image_takes_dylib( 0, 0, 0xaa64, 0 ) );
    CHECK( ios_image_takes_dylib( 0, 0, 0xaa64, 1 ) );
    /* an unmarked plain-x64 same-named file in the game folder: still its file */
    CHECK( !ios_image_takes_dylib( 0, 0, 0x8664, 0 ) );
    /* i386 code is data for the CPU module: by the marker rule (the dylib lookup has none) */
    CHECK( !ios_image_takes_dylib( 0, 0, 0x014c, 0 ) );
}

/* ---------- clarification 10: no second instance in the same process ---------- */

/* ---------- clarification 13: allocation lines ---------- */

static void test_alloc_log(void)
{
    const unsigned int commit = 0x1000, reserve = 0x2000, top_down = 0x100000;

    /* a failed call: logged, whatever it asked for */
    CHECK( ios_alloc_log_kind( commit, 1, 0xc0000018 /* conflicting addresses */ ) == IOS_ALLOC_LOG_FAILED );
    CHECK( ios_alloc_log_kind( reserve | commit, 0, 0xc0000017 /* no memory */ ) == IOS_ALLOC_LOG_FAILED );
    CHECK( ios_alloc_log_kind( commit, 0, 0xc000000d ) == IOS_ALLOC_LOG_FAILED );
    /* MEM_RESERVE at a given base: logged on success and on failure */
    CHECK( ios_alloc_log_kind( reserve, 1, 0 ) == IOS_ALLOC_LOG_FIXED );
    CHECK( ios_alloc_log_kind( reserve | commit | top_down, 1, 0 ) == IOS_ALLOC_LOG_FIXED );
    CHECK( ios_alloc_log_kind( reserve, 1, 0xc0000018 ) == IOS_ALLOC_LOG_FAILED );
    /* MEM_COMMIT inside an existing reservation, succeeding: not logged */
    CHECK( ios_alloc_log_kind( commit, 1, 0 ) == IOS_ALLOC_LOG_NONE );
    /* MEM_RESERVE with a base of 0, succeeding: not logged */
    CHECK( ios_alloc_log_kind( reserve, 0, 0 ) == IOS_ALLOC_LOG_NONE );
    CHECK( ios_alloc_log_kind( reserve | commit, 0, 0 ) == IOS_ALLOC_LOG_NONE );

}

/* ---------- clarification 14 B: the log folds runs ---------- */

static char alloc_lines[600][256];
static unsigned int alloc_line_count;

static void collect_line( void *ctx, const char *line )
{
    (void)ctx;
    if (alloc_line_count < sizeof(alloc_lines) / sizeof(alloc_lines[0]))
        snprintf( alloc_lines[alloc_line_count], sizeof(alloc_lines[0]), "%s", line );
    alloc_line_count++;
}

static struct ios_alloc_event failure( uint64_t base, uint32_t status )
{
    struct ios_alloc_event ev;

    memset( &ev, 0, sizeof(ev) );
    ev.base = base;
    ev.size = 0x10000;
    ev.type = 0x3000;   /* MEM_COMMIT | MEM_RESERVE */
    ev.prot = 0x40;     /* PAGE_EXECUTE_READWRITE */
    ev.status = status;
    ev.got = base;
    ev.got_size = 0x10000;
    return ev;
}

static void log_event( struct ios_alloc_log *log, const struct ios_alloc_event *ev )
{
    ios_alloc_log_event( log, ios_alloc_log_kind( ev->type, ev->base != 0, ev->status ), ev,
                         collect_line, NULL );
}

static void test_alloc_fold(void)
{
    struct ios_alloc_log log;
    struct ios_alloc_event ev;
    unsigned int i;

    /* the device run: 300 failures walking down from 0x123b10000 in 64 KB steps: one line,
     * written when the run ends (here at the next call, a successful commit) */
    memset( &log, 0, sizeof(log) );
    alloc_line_count = 0;
    for (i = 0; i < 300; i++)
    {
        ev = failure( 0x123b10000ull - (uint64_t)i * 0x10000, 0xc0000018 );
        log_event( &log, &ev );
    }
    CHECK( alloc_line_count == 0 );   /* the run isn't over yet */
    ev = failure( 0x200000000ull, 0 );
    ev.type = 0x1000;
    log_event( &log, &ev );
    CHECK( alloc_line_count == 1 );
    CHECK_STR( alloc_lines[0], "alloc failed x300: bases 0x123b10000..0x122860000 step -0x10000 "
                               "size 0x10000 type 0x3000 prot 0x40 status 0xc0000018" );

    /* a failure with another status breaks the run; a run of one is clarification 13's line */
    memset( &log, 0, sizeof(log) );
    alloc_line_count = 0;
    for (i = 0; i < 3; i++)
    {
        ev = failure( 0x150000000ull + (uint64_t)i * 0x20000, 0xc0000018 );
        log_event( &log, &ev );
    }
    ev = failure( 0x150060000ull, 0xc0000017 );
    log_event( &log, &ev );
    CHECK( alloc_line_count == 1 );
    CHECK_STR( alloc_lines[0], "alloc failed x3: bases 0x150000000..0x150040000 step 0x20000 "
                               "size 0x10000 type 0x3000 prot 0x40 status 0xc0000018" );
    ios_alloc_log_flush( &log, collect_line, NULL );
    CHECK( alloc_line_count == 2 );
    CHECK_STR( alloc_lines[1], "alloc failed: base 0x150060000 size 0x10000 type 0x3000 prot 0x40 "
                               "zero_bits 0 status 0xc0000017" );
    ios_alloc_log_flush( &log, collect_line, NULL );   /* nothing left */
    CHECK( alloc_line_count == 2 );

    /* a different step breaks the run too */
    memset( &log, 0, sizeof(log) );
    alloc_line_count = 0;
    ev = failure( 0x160000000ull, 0xc0000018 ); log_event( &log, &ev );
    ev = failure( 0x160010000ull, 0xc0000018 ); log_event( &log, &ev );
    ev = failure( 0x160030000ull, 0xc0000018 ); log_event( &log, &ev );
    CHECK( alloc_line_count == 1 );
    CHECK( !strncmp( alloc_lines[0], "alloc failed x2: bases 0x160000000..0x160010000 step 0x10000 ", 61 ) );

    /* after a folded run, a reservation at a given base still gets its line */
    memset( &log, 0, sizeof(log) );
    alloc_line_count = 0;
    for (i = 0; i < 10; i++)
    {
        ev = failure( 0x170000000ull - (uint64_t)i * 0x10000, 0xc0000018 );
        log_event( &log, &ev );
    }
    ev = failure( 0x180000000ull, 0 );
    ev.type = 0x2000;
    log_event( &log, &ev );
    CHECK( alloc_line_count == 2 );
    CHECK( !strncmp( alloc_lines[0], "alloc failed x10: ", 18 ) );
    CHECK_STR( alloc_lines[1], "alloc at 0x180000000 size 0x10000 type 0x2000 prot 0x40: status 0, "
                               "got 0x180000000 size 0x10000" );

    /* a run is written at 4096 events */
    memset( &log, 0, sizeof(log) );
    alloc_line_count = 0;
    for (i = 0; i < 4097; i++)
    {
        ev = failure( 0x400000000ull + (uint64_t)i * 0x10000, 0xc0000018 );
        log_event( &log, &ev );
    }
    CHECK( alloc_line_count == 1 );
    CHECK( !strncmp( alloc_lines[0], "alloc failed x4096: ", 20 ) );
    CHECK( log.count == 1 );   /* the 4097th starts a new run */

    /* the cap counts written lines: 512, then the 513th is the suppression line, then nothing */
    memset( &log, 0, sizeof(log) );
    alloc_line_count = 0;
    for (i = 0; i < 600; i++)
    {
        ev = failure( 0x190000000ull + (uint64_t)i * 0x10000, 0 );
        ev.type = 0x2000;
        log_event( &log, &ev );
    }
    CHECK( alloc_line_count == 513 );
    CHECK( !strncmp( alloc_lines[511], "alloc at ", 9 ) );
    CHECK_STR( alloc_lines[512], "alloc: further allocation lines suppressed (512 so far)" );
}

/* ---------- clarification 14 A: memory outside Wine's views ---------- */

static void test_free_region(void)
{
    uint64_t ab, end;

    /* an address inside a host region: reserved, with 64 KB bounds, clipped to the next view */
    CHECK( ios_free_region_answer( 0x123b10000ull, 0x140000000ull, 0, 1, 0x123a04000ull, 0x123b24000ull,
                                   &ab, &end ) == IOS_FREE_RESERVED );
    CHECK( ab == 0x123a00000ull && end == 0x123b30000ull );
    CHECK( ios_free_region_answer( 0x123b10000ull, 0x123b20000ull, 0, 1, 0x123a04000ull, 0x123b24000ull,
                                   &ab, &end ) == IOS_FREE_RESERVED );
    CHECK( end == 0x123b20000ull );
    /* an address below a host region: free up to the region's start rounded down */
    CHECK( ios_free_region_answer( 0x120000000ull, 0x140000000ull, 0, 1, 0x120234000ull, 0x120300000ull,
                                   &ab, &end ) == IOS_FREE_FREE );
    CHECK( end == 0x120230000ull );
    /* the next view comes first: free up to it */
    CHECK( ios_free_region_answer( 0x120000000ull, 0x120100000ull, 0, 1, 0x120234000ull, 0x120300000ull,
                                   &ab, &end ) == IOS_FREE_FREE );
    CHECK( end == 0x120100000ull );
    /* a free gap shorter than 64 KB: the block is in use, reserved */
    CHECK( ios_free_region_answer( 0x120004000ull, 0x140000000ull, 0, 1, 0x12000c000ull, 0x120020000ull,
                                   &ab, &end ) == IOS_FREE_RESERVED );
    CHECK( ab == 0x120000000ull && end == 0x120020000ull );
    CHECK( ios_free_region_answer( 0x120004000ull, 0x120008000ull, 0, 0, 0, 0, &ab, &end ) == IOS_FREE_RESERVED );
    CHECK( ab == 0x120000000ull && end == 0x120008000ull );
    /* an address inside the exe window (or another range Wine keeps): upstream's answer */
    CHECK( ios_free_region_answer( 0x150000000ull, 0x160000000ull, 1, 1, 0x140000000ull, 0x160000000ull,
                                   &ab, &end ) == IOS_FREE_UPSTREAM );
    CHECK( ab == 0 && end == 0x160000000ull );
    /* no host region at all: free up to the next view */
    CHECK( ios_free_region_answer( 0x300000000ull, 0x380000000ull, 0, 0, 0, 0, &ab, &end ) == IOS_FREE_FREE );
    CHECK( end == 0x380000000ull );
}

/* ---------- clarification 15: large memory events ---------- */

static void test_mem_events(void)
{
    unsigned int lines = 0, i, written = 0, suppressed = 0, none = 0;

    /* 1 MB or more: logged; 1 MB minus 64 KB: not */
    CHECK( ios_mem_event_wanted( IOS_MEM_ALLOC, 0x100000 ) );
    CHECK( ios_mem_event_wanted( IOS_MEM_FREE, 0x100000 ) );
    CHECK( ios_mem_event_wanted( IOS_MEM_MAP, 0x1904000 ) );
    CHECK( ios_mem_event_wanted( IOS_MEM_UNMAP, 0x100000 ) );
    CHECK( !ios_mem_event_wanted( IOS_MEM_ALLOC, 0xf0000 ) );
    CHECK( !ios_mem_event_wanted( IOS_MEM_FREE, 0xf0000 ) );
    CHECK( !ios_mem_event_wanted( IOS_MEM_MAP, 0xf0000 ) );
    CHECK( !ios_mem_event_wanted( IOS_MEM_UNMAP, 0xf0000 ) );
    /* an image of 64 KB: logged */
    CHECK( ios_mem_event_wanted( IOS_MEM_IMAGE, 0x10000 ) );
    CHECK( !ios_mem_event_wanted( 0, 0x10000000 ) );
    /* 256 lines, then the suppression line once, then nothing */
    for (i = 0; i < 300; i++)
    {
        switch (ios_mem_event_take( &lines ))
        {
        case IOS_MEM_LINE_WRITE:    CHECK( !suppressed ); written++; break;
        case IOS_MEM_LINE_SUPPRESS: suppressed++; break;
        default:                    CHECK( suppressed == 1 ); none++; break;
        }
    }
    CHECK( written == 256 && suppressed == 1 && none == 43 );
}

/* clarification 16: the address an image view's caller asked for */
static void test_image_asked(void)
{
    char buf[96], tiny[12];

    CHECK( ios_image_asked_base( 0 ) == 0 );
    CHECK( ios_image_asked_base( 0x7000012345ull ) == 0x7000010000ull );
    CHECK( ios_image_asked_base( 0x150000000ull ) == 0x150000000ull );
    CHECK( ios_image_asked_base( 0xffffull ) == 0 );
    /* at its preferred base: nothing added */
    CHECK_STR( ios_image_asked_note( buf, sizeof(buf), 0x150000000ull, 0, 0x140000000ull, 0x140000000ull ), "" );
    CHECK_STR( ios_image_asked_note( buf, sizeof(buf), 0, 0, 0x7096400000ull, 0x140000000ull ), ", asked any" );
    CHECK_STR( ios_image_asked_note( buf, sizeof(buf), 0x150000000ull, 0, 0x7096400000ull, 0x140000000ull ),
               ", asked 0x150000000" );
    CHECK_STR( ios_image_asked_note( buf, sizeof(buf), 0, 0x7fffffffull, 0x7096400000ull, 0x140000000ull ),
               ", asked any, limit 0x7fffffff" );
    CHECK_STR( ios_image_asked_note( buf, sizeof(buf), 0x60000000ull, 0xffffffffull, 0x7096400000ull, 0x140000000ull ),
               ", asked 0x60000000, limit 0xffffffff" );
    /* a short buffer stays terminated */
    ios_image_asked_note( tiny, sizeof(tiny), 0x150000000ull, 0x7fffffffull, 0x7096400000ull, 0x140000000ull );
    CHECK( strlen( tiny ) == sizeof(tiny) - 1 );
    CHECK( ios_image_asked_note( buf, 0, 0, 0, 1, 2 ) == buf );
}

/* ---------- clarification 17: DLL images on the 64 KB granularity ---------- */

static void test_image_granular(void)
{
    /* the spec's values: an app instance and the exe window are aligned; dyld's placement
     * (uxtheme.dll at 0x17290c000) and an old instance (0x16c78c000) aren't */
    CHECK( ios_image_granular( (const void *)(uintptr_t)0x16c790000ull ) );
    CHECK( ios_image_granular( (const void *)(uintptr_t)0x140000000ull ) );
    CHECK( !ios_image_granular( (const void *)(uintptr_t)0x16c78c000ull ) );
    CHECK( !ios_image_granular( (const void *)(uintptr_t)0x17290c000ull ) );
    /* a 16 KB host page or a 4 KB step off a 64 KB boundary isn't enough */
    CHECK( !ios_image_granular( (const void *)(uintptr_t)0x140004000ull ) );
    CHECK( !ios_image_granular( (const void *)(uintptr_t)0x140001000ull ) );

    /* which image a mapping registers */
    /* first use, dyld's mapping 64 KB aligned: dyld's mapping, as before */
    CHECK( ios_dylib_take( 0, !ios_image_granular( (const void *)(uintptr_t)0x140000000ull ) ) ==
           IOS_DYLIB_TAKE_FIRST );
    /* first use, dyld's mapping not aligned: an instance at once */
    CHECK( ios_dylib_take( 0, !ios_image_granular( (const void *)(uintptr_t)0x17290c000ull ) ) ==
           IOS_DYLIB_TAKE_INSTANCE );
    /* another process, aligned or not (C4): an instance */
    CHECK( ios_dylib_take( 1, 0 ) == IOS_DYLIB_TAKE_INSTANCE );
    CHECK( ios_dylib_take( 0, 1 ) == IOS_DYLIB_TAKE_INSTANCE );
    CHECK( ios_dylib_take( 1, 1 ) == IOS_DYLIB_TAKE_INSTANCE );
}

/* ---------- clarification 18: the window is for programs that can't move ---------- */

static void put16( unsigned char *p, unsigned int v ) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; }
static void put32( unsigned char *p, uint32_t v ) { put16( p, v & 0xffff ); put16( p + 2, v >> 16 ); }

/* a minimal PE header at e_lfanew 0x80: PE32+ (magic 0x20b) or PE32 (0x10b) */
static size_t make_pe( unsigned char *buf, size_t len, unsigned int magic, unsigned int file_charact,
                       unsigned int dll_charact, uint32_t rva_count, uint32_t reloc_size )
{
    const size_t lfanew = 0x80, opt = lfanew + 4 + 20;
    size_t count_off = magic == 0x20b ? 108 : 92, dir_off = magic == 0x20b ? 112 : 96;
    size_t opt_size = dir_off + 16 * 8, dllch_off = 70;

    memset( buf, 0, len );
    buf[0] = 'M'; buf[1] = 'Z';
    put32( buf + 0x3c, lfanew );
    memcpy( buf + lfanew, "PE\0\0", 4 );
    put16( buf + lfanew + 4, magic == 0x20b ? 0x8664 : 0x014c );
    put16( buf + lfanew + 4 + 16, (unsigned int)opt_size );
    put16( buf + lfanew + 4 + 18, file_charact );
    put16( buf + opt, magic );
    put16( buf + opt + dllch_off, dll_charact );
    put32( buf + opt + count_off, rva_count );
    put32( buf + opt + dir_off + 5 * 8, reloc_size ? 0x2000 : 0 );   /* VirtualAddress */
    put32( buf + opt + dir_off + 5 * 8 + 4, reloc_size );
    return opt + opt_size;
}

static void test_wants_window(void)
{
    unsigned char hdr[1024];
    size_t end;

    /* the spec's values: the launcher (EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE; HIGH_ENTROPY_VA,
     * DYNAMIC_BASE, NX_COMPAT, TERMINAL_SERVER_AWARE; relocations) leaves the window free */
    CHECK( !ios_image_wants_window( 0x0022, 0x8160, 0x1200 ) );
    /* relocations stripped, or none: it can't move, so it takes the window */
    CHECK( ios_image_wants_window( 0x0023, 0x8160, 0x1200 ) );
    CHECK( ios_image_wants_window( 0x0022, 0x8160, 0 ) );
    /* DYNAMIC_BASE or HIGH_ENTROPY_VA missing: Windows may load it at its preferred base */
    CHECK( ios_image_wants_window( 0x0022, 0x8120, 0x1200 ) );
    CHECK( ios_image_wants_window( 0x0022, 0x8140, 0x1200 ) );
    CHECK( ios_image_wants_window( 0x0022, 0x0000, 0x1200 ) );
    /* the other bits don't matter */
    CHECK( !ios_image_wants_window( 0x0022 | 0x0100, 0x0060, 1 ) );
    CHECK( !ios_image_wants_window( 0x0002, 0xffff, 0x1200 ) );
    CHECK( ios_image_wants_window( 0xffff, 0xffff, 0x1200 ) );

    /* the relocation directory from the headers: PE32+ and PE32 */
    end = make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 16, 0x1200 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0x1200 );
    CHECK( ios_pe_reloc_dir_size( hdr, end ) == 0x1200 );
    CHECK( !ios_image_wants_window( 0x0022, 0x8160, ios_pe_reloc_dir_size( hdr, end ) ) );
    make_pe( hdr, sizeof(hdr), 0x10b, 0x0102, 0x0140, 16, 0x345 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0x345 );
    /* the game: relocations stripped and no directory */
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0023, 0x8160, 16, 0 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
    CHECK( ios_image_wants_window( 0x0023, 0x8160, ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) ) );
    /* no relocation entry: NumberOfRvaAndSizes 5 or less */
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 5, 0x1200 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 6, 0x1200 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0x1200 );
    /* headers cut short: nothing read past len */
    end = make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 16, 0x1200 );
    CHECK( ios_pe_reloc_dir_size( hdr, 0x80 + 24 + 112 + 5 * 8 + 7 ) == 0 );
    CHECK( ios_pe_reloc_dir_size( hdr, 0x80 + 24 + 112 + 5 * 8 + 8 ) == 0x1200 );
    CHECK( ios_pe_reloc_dir_size( hdr, 0x80 + 3 ) == 0 );
    CHECK( ios_pe_reloc_dir_size( hdr, 0x3f ) == 0 );
    CHECK( ios_pe_reloc_dir_size( NULL, 4096 ) == 0 );
    /* an optional header too small to hold the entry */
    put16( hdr + 0x80 + 4 + 16, 112 + 5 * 8 + 7 );
    CHECK( ios_pe_reloc_dir_size( hdr, end ) == 0 );
    put16( hdr + 0x80 + 4 + 16, 112 + 5 * 8 + 8 );
    CHECK( ios_pe_reloc_dir_size( hdr, end ) == 0x1200 );
    /* not a PE: no MZ, no PE signature, an unknown magic, e_lfanew past the end */
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 16, 0x1200 );
    hdr[0] = 'Z';
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 16, 0x1200 );
    hdr[0x81] = 'X';
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 16, 0x1200 );
    put16( hdr + 0x80 + 24, 0x107 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
    make_pe( hdr, sizeof(hdr), 0x20b, 0x0022, 0x8160, 16, 0x1200 );
    put32( hdr + 0x3c, 0xfffffff0u );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
    put32( hdr + 0x3c, sizeof(hdr) - 10 );
    CHECK( ios_pe_reloc_dir_size( hdr, sizeof(hdr) ) == 0 );
}

/* ---------- clarification 19: a DLL's header carries its actual base ---------- */

static uint64_t get64( const unsigned char *p )
{
    uint64_t v = 0;
    int i;

    for (i = 7; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static void test_header_base(void)
{
    static char image[0x20000];
    const size_t opt = 0x80 + 24;
    unsigned char hdr[1024], before[1024];
    uint64_t base;
    const char *next;
    size_t end;

    /* the header range: the spec's values, then the edges */
    CHECK( ios_header_copy_size( 0x400, 0x4000, 0x10000 ) == 0x4000 );   /* our DLLs, 16 KB pages */
    CHECK( ios_header_copy_size( 0x400, 0x4000, 0x1000 ) == 0 );         /* sections from 0x1000 */
    CHECK( ios_header_copy_size( 0x400, 0x1000, 0x1000 ) == 0x1000 );    /* 4 KB pages: fits */
    CHECK( ios_header_copy_size( 0x4000, 0x4000, 0x4000 ) == 0x4000 );   /* exactly up to the section */
    CHECK( ios_header_copy_size( 0x4001, 0x4000, 0x8000 ) == 0x8000 );
    CHECK( ios_header_copy_size( 0x4001, 0x4000, 0x7fff ) == 0 );
    CHECK( ios_header_copy_size( 0x400, 0x4000, 0xffffffffu ) == 0x4000 ); /* no section */
    CHECK( ios_header_copy_size( 0, 0x4000, 0x10000 ) == 0 );
    CHECK( ios_header_copy_size( 0x400, 0, 0x10000 ) == 0 );

    /* PE32+: ImageBase is the 8 bytes at 24 of the optional header; nothing else changes */
    end = make_pe( hdr, sizeof(hdr), 0x20b, 0x2022, 0x0160, 16, 0x1200 );
    put32( hdr + opt + 20, 0x10000 );        /* BaseOfCode */
    put32( hdr + opt + 24, 0x80000000u );    /* ImageBase 0x180000000 */
    put32( hdr + opt + 28, 0x1 );
    put32( hdr + opt + 32, 0x10000 );        /* SectionAlignment */
    CHECK( ios_pe_image_base( hdr, end, &base ) && base == 0x180000000ull );
    memcpy( before, hdr, sizeof(hdr) );
    CHECK( ios_pe_set_image_base( hdr, end, 0x16c790000ull ) );
    CHECK( get64( hdr + opt + 24 ) == 0x16c790000ull );
    CHECK( ios_pe_image_base( hdr, end, &base ) && base == 0x16c790000ull );
    CHECK( !memcmp( hdr, before, opt + 24 ) );
    CHECK( !memcmp( hdr + opt + 32, before + opt + 32, sizeof(hdr) - opt - 32 ) );
    /* the header range alone is enough: the field ends 32 bytes into the optional header */
    CHECK( ios_pe_set_image_base( hdr, opt + 32, 0x180000000ull ) );
    CHECK( get64( hdr + opt + 24 ) == 0x180000000ull );
    CHECK( !ios_pe_set_image_base( hdr, opt + 31, 0x16c790000ull ) );
    CHECK( !ios_pe_image_base( hdr, opt + 31, &base ) );
    CHECK( get64( hdr + opt + 24 ) == 0x180000000ull );

    /* PE32 (an i386 image): 4 bytes at 28, after BaseOfData; only values below 4 GB */
    end = make_pe( hdr, sizeof(hdr), 0x10b, 0x0102, 0x0140, 16, 0x345 );
    put32( hdr + opt + 24, 0x2000 );         /* BaseOfData */
    put32( hdr + opt + 28, 0x00400000 );
    put32( hdr + opt + 32, 0x1000 );
    CHECK( ios_pe_image_base( hdr, end, &base ) && base == 0x400000 );
    CHECK( ios_pe_set_image_base( hdr, end, 0x10000000 ) );
    CHECK( ios_pe_image_base( hdr, end, &base ) && base == 0x10000000 );
    CHECK( hdr[opt + 24] == 0x00 && hdr[opt + 25] == 0x20 && hdr[opt + 32] == 0x00 && hdr[opt + 33] == 0x10 );
    CHECK( !ios_pe_set_image_base( hdr, end, 0x100000000ull ) );
    CHECK( ios_pe_image_base( hdr, end, &base ) && base == 0x10000000 );

    /* not a PE, or an optional header too small to hold ImageBase */
    end = make_pe( hdr, sizeof(hdr), 0x20b, 0x2022, 0x0160, 16, 0x1200 );
    put16( hdr + 0x80 + 4 + 16, 31 );
    CHECK( !ios_pe_image_base( hdr, end, &base ) );
    CHECK( !ios_pe_set_image_base( hdr, end, 1 ) );
    make_pe( hdr, sizeof(hdr), 0x20b, 0x2022, 0x0160, 16, 0x1200 );
    hdr[0] = 'Z';
    CHECK( !ios_pe_image_base( hdr, end, &base ) );
    make_pe( hdr, sizeof(hdr), 0x20b, 0x2022, 0x0160, 16, 0x1200 );
    put16( hdr + opt, 0x107 );
    CHECK( !ios_pe_set_image_base( hdr, end, 1 ) );
    CHECK( !ios_pe_image_base( NULL, 4096, &base ) );

    /* Part B's place of an address in an image: headers 0x4000 copied, data from 0x10000 */
    CHECK( ios_dylib_place( image, image, image + 0x10000, image + 0x20000, image + 0x4000, 1, &next ) ==
           IOS_PLACE_IMAGE_DATA && next == image + 0x4000 );
    CHECK( ios_dylib_place( image + 0x3fff, image, image + 0x10000, image + 0x20000, image + 0x4000, 1, &next ) ==
           IOS_PLACE_IMAGE_DATA && next == image + 0x4000 );
    CHECK( ios_dylib_place( image + 0x4000, image, image + 0x10000, image + 0x20000, image + 0x4000, 1, &next ) ==
           IOS_PLACE_IMAGE_CODE && next == image + 0x10000 );
    CHECK( ios_dylib_place( image + 0x10000, image, image + 0x10000, image + 0x20000, image + 0x4000, 1, &next ) ==
           IOS_PLACE_IMAGE_DATA && next == image + 0x20000 );
    /* signed headers (no copy) stay code, as before */
    CHECK( ios_dylib_place( image, image, image + 0x10000, image + 0x20000, image + 0x1000, 0, &next ) ==
           IOS_PLACE_IMAGE_CODE && next == image + 0x10000 );
    CHECK( ios_dylib_place( image, image, image + 0x10000, image + 0x20000, NULL, 0, &next ) ==
           IOS_PLACE_IMAGE_CODE && next == image + 0x10000 );

    /* making signed headers writable is refused; the copy, other ranges and wider ranges aren't */
    CHECK( ios_header_write_refused( image, 0x1000, image, image + 0x1000, 0 ) );
    CHECK( ios_header_write_refused( image + 0x800, 0x800, image, image + 0x1000, 0 ) );
    CHECK( !ios_header_write_refused( image, 0x1001, image, image + 0x1000, 0 ) );
    CHECK( !ios_header_write_refused( image + 0x1000, 0x1000, image, image + 0x1000, 0 ) );
    CHECK( !ios_header_write_refused( image, 0x1000, image, image + 0x4000, 1 ) );
    CHECK( !ios_header_write_refused( image, 0x1000, image, NULL, 0 ) );
    CHECK( !ios_header_write_refused( image, 0x1000, image + 0x1000, image + 0x2000, 0 ) );
}

static void test_loaded_again(void)
{
    static const char *const advapi_names[] =
    {
        "advapi32.dll",                                   /* LoadLibraryW by base name */
        "ADVAPI32.DLL",
        "\\??\\C:\\windows\\system32\\advapi32.dll",      /* full path, LOAD_LIBRARY_SEARCH_SYSTEM32 */
        "C:\\Windows\\System32\\AdvApi32.dll",
        "\\??\\C:\\windows\\sysx64\\advapi32.dll",        /* the farm the loader fell back to */
        "C:/windows/system32/advapi32.dll",
    };
    char first[256], other[256];
    int owner_a = 0, owner_b = 0;
    unsigned int i;

    /* every way of asking for the DLL gives the dylib the loaded copy came from (a Godot/.NET 9
     * game: CoreCLR asked again for advapi32, kernel32 and ntdll and got second instances) */
    CHECK( !ios_dylib_path( "/app/PE/wine", advapi_names[0], first, sizeof(first) ) );
    CHECK_STR( first, "/app/PE/wine/libadvapi32.dll.dylib" );
    for (i = 1; i < sizeof(advapi_names) / sizeof(advapi_names[0]); i++)
    {
        CHECK( !ios_dylib_path( "/app/PE/wine", advapi_names[i], other, sizeof(other) ) );
        CHECK_STR( other, first );
    }
    /* another DLL, or the same name for the other machine's directory, is another dylib */
    CHECK( !ios_dylib_path( "/app/PE/wine", "\\??\\C:\\windows\\system32\\advapi32res.dll", other, sizeof(other) ) );
    CHECK( strcmp( other, first ) );
    CHECK( !ios_dylib_path( "/app/PE/wine", "kernel32.dll", other, sizeof(other) ) );
    CHECK( strcmp( other, first ) );
    CHECK( !ios_dylib_path( "/app/PE/aarch64", "advapi32.dll", other, sizeof(other) ) );
    CHECK( strcmp( other, first ) );

    /* the calling process's own view at the instance's start is handed back */
    CHECK( ios_dylib_view_reusable( 1, 1, &owner_a, &owner_a ) );
    /* another pseudo-process's instance: a new instance for this one (Part C4) */
    CHECK( !ios_dylib_view_reusable( 1, 1, &owner_b, &owner_a ) );
    /* a view that starts elsewhere (the instance's view is gone, another lies over its address),
     * or that isn't a dylib image view: not the loaded copy */
    CHECK( !ios_dylib_view_reusable( 0, 1, &owner_a, &owner_a ) );
    CHECK( !ios_dylib_view_reusable( 1, 0, &owner_a, &owner_a ) );
    /* the app's own views (no owner) never count */
    CHECK( !ios_dylib_view_reusable( 1, 1, NULL, NULL ) );
}

/* ---------- clarification 8: a DLL's 64-bit machine against its process ---------- */

static void test_image_machine(void)
{
    /* the device run: an ARM64 program got system32's ARM64EC kernel32 (0x8664): refused */
    CHECK( !ios_image_fits_process( 0xaa64, 0x8664, 0 ) );
    CHECK( !ios_image_fits_process( 0xaa64, 0x8664, 1 ) );
    /* an ARM64 program takes ARM64 images, hybrid or not */
    CHECK( ios_image_fits_process( 0xaa64, 0xaa64, 0 ) );
    CHECK( ios_image_fits_process( 0xaa64, 0xaa64, 1 ) );
    /* an x64 program takes the ARM64EC builds and ARM64X images, not plain ARM64 ones */
    CHECK( ios_image_fits_process( 0x8664, 0x8664, 0 ) );
    CHECK( ios_image_fits_process( 0x8664, 0xaa64, 1 ) );
    CHECK( !ios_image_fits_process( 0x8664, 0xaa64, 0 ) );
    /* clarification 11 (a kept session's 32-bit game mapped the ARM64EC win32u.dll beside its
     * ARM64 side): a WoW64 process refuses an x64-machine image with ARM64EC metadata */
    CHECK( !ios_image_fits_process( 0x014c, 0x8664, 1 ) );
    /* and keeps upstream's rules for plain x64, ARM64 (hybrid or not) and 32-bit images */
    CHECK( ios_image_fits_process( 0x014c, 0x8664, 0 ) );
    CHECK( ios_image_fits_process( 0x014c, 0xaa64, 0 ) );
    CHECK( ios_image_fits_process( 0x014c, 0xaa64, 1 ) );
    CHECK( ios_image_fits_process( 0x014c, 0x014c, 0 ) );
    /* a main image not known yet accepts every image */
    CHECK( ios_image_fits_process( 0, 0x8664, 0 ) );
    CHECK( ios_image_fits_process( 0, 0x8664, 1 ) );
    CHECK( ios_image_fits_process( 0, 0xaa64, 0 ) );
    CHECK( ios_image_fits_process( 0, 0xaa64, 1 ) );
    CHECK( ios_image_fits_process( 0, 0x014c, 0 ) );
    /* images that aren't 64-bit are left alone */
    CHECK( ios_image_fits_process( 0xaa64, 0x014c, 0 ) );
    CHECK( ios_image_fits_process( 0x8664, 0x014c, 0 ) );
}

/* ---------- Part E4: the window holds only guest requests (public-4 device run) ---------- */

/* where map_reserved_area puts a general allocation, as on iOS: the first reserved area the
 * request may use. Areas: the process's own guest window, then an ordinary reservation above
 * it. Returns the address, or 0 when it would go to the free address space instead. */
static uint64_t mock_place( uint64_t window, uint64_t other, uint64_t other_size,
                            uint64_t range_low, uint64_t range_high, uint64_t size )
{
    /* the own window: only for a request the rule allows */
    if (range_low < window + IOS_4G && range_high > window &&
        ios_win_request_in_window( window, range_low, range_high ))
        return range_low > window ? range_low : window;
    if (range_low < other + other_size && range_high > other && other_size >= size)
        return range_low > other ? range_low : other;
    return 0;
}

static void test_window_requests(void)
{
    const uint64_t b = 0x7000000000ull, other = 0x9000000000ull;
    const uint64_t user_low = IOS_LOWEST_ADDRESS, user_high = 0x7fffffff0000ull;
    uint64_t usd;

    /* the rule */
    CHECK( ios_win_request_in_window( b, b + 0x10000, b + 0x80000000ull ) );     /* guest, 2 GB */
    CHECK( ios_win_request_in_window( b, b + 0x10000, b + IOS_4G ) );            /* guest, 4 GB */
    CHECK( !ios_win_request_in_window( b, user_low, user_high ) );               /* no limit */
    CHECK( !ios_win_request_in_window( b, b, b + IOS_4G + 0x1000 ) );            /* past it */
    CHECK( !ios_win_request_in_window( 0, b, b + 0x1000 ) );
    CHECK( !ios_win_request_in_window( b, b + 0x2000, b + 0x2000 ) );

    /* the shared data page (a unix-side request with no limit) lands outside [B, B + 4 GB):
     * in the device run it went to B, the 32-bit program's NULL page */
    usd = mock_place( b, other, 0x100000, user_low, user_high, 0x1000 );
    CHECK( usd && (usd < b || usd >= b + IOS_4G) );
    CHECK( usd == other );

    /* a guest request (translated: [B + 64 KB, B + 2 GB)) still lands in the window */
    CHECK( mock_place( b, other, 0x100000, b + 0x10000, b + 0x80000000ull, 0x1000 ) == b + 0x10000 );

    /* with real memory: a window and another area, the page placed by the same rule, then the
     * window's low 64 KB made inaccessible as for the 32-bit program's NULL region. The page
     * is still readable (TickCount's offset); placed in the window it would fault here. */
    {
        unsigned char *win = mmap( NULL, 0x20000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
        unsigned char *area = mmap( NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
        unsigned char *page;

        CHECK( win != MAP_FAILED && area != MAP_FAILED );
        if (win == MAP_FAILED || area == MAP_FAILED) return;
        page = (unsigned char *)(uintptr_t)mock_place( (uintptr_t)win, (uintptr_t)area, 0x4000,
                                                       0x10000, ~(uint64_t)0 >> 1, 0x1000 );
        CHECK( page == area );
        if (page != area) return;
        memset( page, 0x5a, 0x1000 );
        CHECK( !mprotect( win, 0x10000, PROT_NONE ) );
        CHECK( page[0x320] == 0x5a );
        munmap( win, 0x20000 );
        munmap( area, 0x4000 );
    }
}

/* ---------- Part E4: builtins named by guest address (fifth device run) ---------- */

/* the lookup get_builtin_module does on iOS: the first registered builtin that matches */
static int mock_find_builtin( const uint64_t *registered, int count, uint64_t query, uint64_t wow_base )
{
    int i;

    for (i = 0; i < count; i++) if (ios_module_match( registered[i], query, wow_base )) return i;
    return -1;
}

static void test_module_match(void)
{
    const uint64_t b1 = 0x700000000ull, b2 = 0x900000000ull;   /* two 32-bit processes' windows */
    const uint64_t registered[] =
    {
        b1 + 0xfead0000ull,          /* the 32-bit winemetal.dll of process 1 */
        b2 + 0xfead0000ull,          /* the same DLL at the same guest base in process 2 */
        0x180000000ull,              /* a 64-bit builtin (ntdll of a 64-bit process) */
    };

    /* WoW64 asks with the guest address: found, in the caller's own window */
    CHECK( mock_find_builtin( registered, 3, 0xfead0000ull, b1 ) == 0 );
    CHECK( mock_find_builtin( registered, 3, 0xfead0000ull, b2 ) == 1 );
    /* and with the host address */
    CHECK( mock_find_builtin( registered, 3, b1 + 0xfead0000ull, b1 ) == 0 );
    CHECK( mock_find_builtin( registered, 3, b2 + 0xfead0000ull, b1 ) == 1 );
    /* a 64-bit process: host addresses only; a guest number means nothing there */
    CHECK( mock_find_builtin( registered, 3, 0x180000000ull, 0 ) == 2 );
    CHECK( mock_find_builtin( registered, 3, 0xfead0000ull, 0 ) == -1 );
    /* a guest address that isn't a module of this process, and NULL */
    CHECK( mock_find_builtin( registered, 3, 0xfeac0000ull, b1 ) == -1 );
    CHECK( mock_find_builtin( registered, 3, 0, b1 ) == -1 );
    /* a host address above 4 GB is never shifted by the window */
    CHECK( !ios_module_match( b1 + 0x180000000ull, 0x180000000ull, b1 ) );
}

/* ---------- clarification 7: shared image sections ---------- */

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define SCN_SHARED  0x10000000u
#define SCN_EXECUTE 0x20000000u
#define SCN_READ    0x40000000u
#define SCN_WRITE   0x80000000u
#define PROT_R 1
#define PROT_W 2   /* write-copy, as the loader gives every writable section */
#define PROT_X 4

struct mock_section { uint32_t rva, vsize, raw_ptr, raw_size, chars; };

/* the GameMaker layout of the fourth device run: 4 KB alignment, a writable shared .mydata
 * between two ordinary sections, 16 KB host pages */
static const struct mock_section mock_sections[] =
{
    { 0x1000, 0x1000, 0x400, 0x200, SCN_READ | SCN_EXECUTE },              /* .text   */
    { 0x2000, 0x1000, 0x600, 0x100, SCN_READ | SCN_WRITE | SCN_SHARED },   /* .mydata */
    { 0x3000, 0x1000, 0x800, 0x200, SCN_READ | SCN_WRITE },                /* .data   */
};
#define MOCK_IMAGE 0x4000
#define MOCK_HOST_PAGE 0x4000

static unsigned char mock_file[0xa00];

/* maps the mock image the way map_image_into_view does on iOS: a writable shared section
 * keeps a shared mapping only when ios_shared_section_shareable allows it (not here, so the
 * test fails if it did); every other section is copied from the file and zero-filled, then all
 * get their protections from their characteristics. Returns how many sections went shared. */
static int mock_load( unsigned char *image, unsigned char *prot_per_4k )
{
    unsigned int i, shared = 0;

    memset( image, 0xcc, MOCK_IMAGE );
    for (i = 0; i < ARRAY_SIZE(mock_sections); i++)
    {
        const struct mock_section *s = &mock_sections[i];

        if ((s->chars & SCN_SHARED) && (s->chars & SCN_WRITE) &&
            ios_shared_section_shareable( s->rva, s->vsize, MOCK_HOST_PAGE ))
        {
            shared++;
            continue;
        }
        memcpy( image + s->rva, mock_file + s->raw_ptr, s->raw_size );
        memset( image + s->rva + s->raw_size, 0, s->vsize - s->raw_size );
    }
    for (i = 0; i < ARRAY_SIZE(mock_sections); i++)
    {
        const struct mock_section *s = &mock_sections[i];
        unsigned char p = 0;

        if (s->chars & SCN_READ) p |= PROT_R;
        if (s->chars & SCN_WRITE) p |= PROT_W;
        if (s->chars & SCN_EXECUTE) p |= PROT_X;
        prot_per_4k[s->rva / 0x1000] = p;
    }
    return shared;
}

static void test_shared_section(void)
{
    static unsigned char a[MOCK_IMAGE], b[MOCK_IMAGE];
    unsigned char prot_a[MOCK_IMAGE / 0x1000] = { 0 }, prot_b[MOCK_IMAGE / 0x1000] = { 0 };
    unsigned int i;

    /* the rule */
    CHECK( ios_shared_section_shareable( 0x4000, 0x4000, 0x4000 ) );
    CHECK( ios_shared_section_shareable( 0x8000, 0x8000, 0x4000 ) );
    CHECK( !ios_shared_section_shareable( 0x2000, 0x1000, 0x4000 ) );   /* GameMaker's .mydata */
    CHECK( !ios_shared_section_shareable( 0x4000, 0x1000, 0x4000 ) );   /* shares its host page */
    CHECK( !ios_shared_section_shareable( 0x1000, 0x4000, 0x4000 ) );   /* starts inside one */
    CHECK( !ios_shared_section_shareable( 0x4000, 0, 0x4000 ) );
    CHECK( !ios_shared_section_shareable( 0x4000, 0x4000, 0 ) );
    CHECK( ios_shared_section_shareable( 0x1000, 0x1000, 0x1000 ) );    /* 4 KB host pages: upstream */

    for (i = 0; i < sizeof(mock_file); i++) mock_file[i] = (unsigned char)(i * 7 + 3);

    /* two processes load the image: it loads, nothing is shared */
    CHECK( mock_load( a, prot_a ) == 0 );
    CHECK( mock_load( b, prot_b ) == 0 );

    /* the section holds the file's data, zero past its raw size */
    CHECK( !memcmp( a + 0x2000, mock_file + 0x600, 0x100 ) );
    for (i = 0x2100; i < 0x3000; i++) if (a[i]) break;
    CHECK( i == 0x3000 );

    /* a write lands in that process's copy only */
    a[0x2010] ^= 0xff;
    CHECK( a[0x2010] != b[0x2010] );
    CHECK( b[0x2010] == mock_file[0x610] );

    /* the neighbours keep their contents and protections */
    CHECK( !memcmp( a + 0x1000, mock_file + 0x400, 0x200 ) && !memcmp( a + 0x3000, mock_file + 0x800, 0x200 ) );
    CHECK( prot_a[1] == (PROT_R | PROT_X) );
    CHECK( prot_a[2] == (PROT_R | PROT_W) );
    CHECK( prot_a[3] == (PROT_R | PROT_W) );
    CHECK( !memcmp( prot_a, prot_b, sizeof(prot_a) ) );
}

int main(void)
{
    test_native_copy();
    test_loaded_again();
    test_image_granular();
    test_wants_window();
    test_header_base();
    test_alloc_log();
    test_alloc_fold();
    test_free_region();
    test_mem_events();
    test_image_asked();
    test_image_machine();
    test_window_requests();
    test_module_match();
    test_shared_section();
    test_user_limit();
    test_big_reserve();
    test_host_scan();
    test_host_pick();
    test_host_place();
    test_host_format();
    test_space_queries();
    test_steer();
    test_pe_nearest_export();
    test_mem_figures();
    test_wow_stack_guard();
    test_laa();
    test_translate();
    test_slots();
    test_exewin();
    test_exewin_regions();
    test_dylib();
    test_exec();
    test_lowwin();
    test_lowwin_threads();
    test_pe_export();
    printf( "%d checks, %d failed\n", checks, failures );
    return failures ? 1 : 0;
}
