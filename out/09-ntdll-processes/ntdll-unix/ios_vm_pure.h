// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 10: the pure parts of memory on iOS. Only the C library is used, so
// tests/test_ios_vm_pure.c runs them on a host with fake bases. virtual.c and ios_dylib.c
// use them with the real address space.

#ifndef MYIOSDECK_IOS_VM_PURE_H
#define MYIOSDECK_IOS_VM_PURE_H

#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#define IOS_4G              ((uint64_t)1 << 32)
#define IOS_2G              ((uint64_t)1 << 31)
#define IOS_GRANULARITY     ((uint64_t)0x10000)
#define IOS_LOWEST_ADDRESS  (IOS_4G + IOS_GRANULARITY)   /* Part A1 */

/* ---------- Part A2: the highest user address ---------- */

/* What 64-bit programs are told: the task's max_address rounded down to 64 KB, never more than
 * the Windows limit. A max_address of 0 (unknown) gives the Windows limit. */
uint64_t ios_vm_user_limit( uint64_t task_max_address, uint64_t windows_limit );

/* ---------- spec 09 round 6: the highest user address, large reservations ----------
 * ios_vm_reported_highest: what SystemBasicInformation (and so GetSystemInfo's
 * lpMaximumApplicationAddress) tells a 64-bit program: the last byte below user_limit, the
 * limit the allocator searches below and checks explicit bases against (ios_vm_user_limit). */
uint64_t ios_vm_reported_highest( uint64_t user_limit );

/* ios_big_reserve_due: a reservation (MEM_RESERVE, placeholder or not) of 1 GB or more.
 * ios_big_reserve_line: "[vm] reserve <size> at <asked base|any> (type <hex>): <status> ->
 * <address> (process <n>[, host range|, iOS placed])" (address 0 after a failure; the placement,
 * item 15, only after a success that took it); returns buf. ios_line_budget_take: 1 while
 * *count is below max (and counts it), else 0. */
#define IOS_BIG_RESERVE_SIZE  0x40000000ull
#define IOS_BIG_RESERVE_LINES 32
enum ios_vm_placed
{
    IOS_PLACED_OTHER,   /* a base, limits, a reserved area: not item 15's choice */
    IOS_PLACED_HOST,    /* item 15: the largest free host range */
    IOS_PLACED_IOS      /* mmap with no address: iOS chose */
};
int ios_big_reserve_due( uint32_t type, uint64_t size );
char *ios_big_reserve_line( char *buf, size_t len, uint64_t size, uint64_t asked, uint32_t type,
                            uint32_t status, uint64_t result, unsigned int process, int placed );
int ios_line_budget_take( unsigned int *count, unsigned int max );

/* ---------- spec 09 round 6 item 15: large allocations in the largest free host range ----------
 *
 * ios_vm_scan walks the host map from lo to hi through region(), which gives the region holding
 * *addr or the next one above it (vm_region_64's rule; nonzero: none above). It keeps the largest
 * IOS_VM_SCAN_MAX free ranges of min_free bytes or more, the largest IOS_VM_SCAN_MAX mapped runs
 * (adjacent regions together) of min_used bytes or more (UINT64_MAX: none), and counts every free
 * byte. Returns 0, or -1 when region() went backwards (the walk stops there). */
#define IOS_VM_SCAN_MAX        32
#define IOS_HOST_RANGE_MIN     0x10000000ull     /* 256 MB: smaller requests stay with iOS */
#define IOS_HOST_RANGE_REWALKS 3                 /* walks again after a range was taken meanwhile */
#define IOS_VM_BAND_START      0x7000000000ull   /* test build 111: iOS put every large mapping above */
#define IOS_VM_PROBE_SIZE      0x40000000ull     /* the boot probe: 1 GB */
struct ios_vm_range
{
    uint64_t     start, end;
    int          prot;      /* mapped runs: the first region's protection */
    int          tag;       /* mapped runs: its user tag, -1 unknown (the caller fills it in) */
    int          share;     /* mapped runs: its share mode, -1 unknown (likewise) */
    unsigned int regions;   /* mapped runs: how many regions */
};
struct ios_vm_scan
{
    struct ios_vm_range free[IOS_VM_SCAN_MAX];
    struct ios_vm_range used[IOS_VM_SCAN_MAX];
    unsigned int        free_count, used_count;
    uint64_t            free_total;
    unsigned int        queries;
};
typedef int (*ios_vm_region_fn)( void *ctx, uint64_t *addr, uint64_t *size, int *prot );
int ios_vm_scan( uint64_t lo, uint64_t hi, uint64_t min_free, uint64_t min_used,
                 ios_vm_region_fn region, void *ctx, struct ios_vm_scan *scan );

/* ios_vm_pick_range: among ranges[0..count) (an index whose bit is set in skip left out), each
 * cut to [floor, ceiling), the largest that holds size bytes at an address aligned to
 * align_mask + 1 (ties: the lower), and in it the highest such address (*addr). Returns its
 * index, or -1. */
int ios_vm_pick_range( const struct ios_vm_range *ranges, unsigned int count, uint64_t size,
                       uint64_t align_mask, uint64_t floor, uint64_t ceiling, uint64_t skip,
                       uint64_t *addr );

/* ios_vm_place: one request's placement. scan() walks the host map (free ranges of min_free bytes
 * or more); try_map() maps at addr without replacing anything: IOS_TRY_OK, IOS_TRY_TAKEN (held
 * now: walk again, at most IOS_HOST_RANGE_REWALKS times) or IOS_TRY_REFUSED (the next range).
 * Returns 0 with *addr, or -1 (nothing fits: the caller's usual path). *tries counts try_map. */
enum { IOS_TRY_OK, IOS_TRY_TAKEN, IOS_TRY_REFUSED };
typedef int (*ios_vm_scan_fn)( void *ctx, uint64_t min_free, struct ios_vm_scan *scan );
typedef int (*ios_vm_try_fn)( void *ctx, uint64_t addr, uint64_t size );
int ios_vm_place( uint64_t size, uint64_t align_mask, uint64_t floor, uint64_t ceiling,
                  ios_vm_scan_fn scan, ios_vm_try_fn try_map, void *ctx, uint64_t *addr,
                  unsigned int *tries );

/* ios_vm_host_range_wanted: whether a request that iOS would place (no base, no limits, not top
 * down) goes to a host range instead: a 64-bit process's (wow 0) of IOS_HOST_RANGE_MIN or more. */
int ios_vm_host_range_wanted( int wow, uint64_t size );

/* the boot probe's outcome; ios_vm_host_floor: the lowest address host ranges are taken from
 * after it: space_start after a successful probe, else IOS_VM_BAND_START (never below
 * space_start) */
enum ios_vm_probe { IOS_PROBE_NOT_RUN, IOS_PROBE_OK, IOS_PROBE_REFUSED, IOS_PROBE_NO_RANGE, IOS_PROBE_NO_MAP };
uint64_t ios_vm_host_floor( int probe, uint64_t space_start );

/* ios_kr_name: the name of a kern_return_t value of <mach/kern_return.h>, NULL for others */
const char *ios_kr_name( int kr );

/* ios_format_host_map: "free <start>-<end> (<GB>), ...; mapped <start>-<end> prot <p> tag <t>
 * sm <s> (<GB>, <n> regions), ...; <GB> free in all", the max_free largest free ranges and the
 * max_used largest mapped runs (0: that part left out), GB to a tenth; tag "?" when unknown, no
 * "sm" when unknown. ios_format_probe: "probe below 0x7000000000: <addr> 1 GB -> KERN_SUCCESS
 * (released)", or "-> <error>; ranges below unused", or "no free 1 GB range; ranges below
 * unused", or "no host map; ranges below unused". Both return buf. */
char *ios_format_host_map( char *buf, size_t len, const struct ios_vm_scan *scan,
                           unsigned int max_free, unsigned int max_used );
char *ios_format_probe( char *buf, size_t len, int probe, uint64_t addr, int kr );

/* ---------- spec 09 item 16: the address space programs are told about ----------
 *
 * ios_vm_space_figures: the private class's answer (interfaces/wine_unix_contract.h,
 * PGIOS_SYSTEM_ADDRESS_SPACE_INFORMATION): available is the free host bytes now, total the boot
 * host map's free bytes, never less than available. ios_vm_cache_fresh: whether a figure taken at
 * `at` (0: never) is still good at `now` (same unit, max_age at most old). */
#define IOS_SPACE_CACHE_MS 250
void ios_vm_space_figures( uint64_t boot_free, uint64_t now_free, uint64_t *total, uint64_t *avail );
int ios_vm_cache_fresh( uint64_t now, uint64_t at, uint64_t max_age );

/* Which memory queries a process makes: at most IOS_QUERY_PER_KIND lines per kind, from distinct
 * callers, and IOS_QUERY_LINES in all. ios_query_log_due records the call and says whether to
 * write its line (the caller serialises calls on one log). */
enum ios_vm_query
{
    IOS_QUERY_BASIC,             /* SystemBasicInformation: lowest, highest, physical bytes */
    IOS_QUERY_EMULATION_BASIC,   /* SystemEmulationBasicInformation: the same */
    IOS_QUERY_PERFORMANCE,       /* SystemPerformanceInformation: available, commit limit,
                                    committed (bytes) */
    IOS_QUERY_VM_COUNTERS,       /* ProcessVmCounters of the own process: working set, virtual
                                    size (bytes) */
    IOS_QUERY_ADDRESS_SPACE,     /* the private class: total, available (bytes) */
    IOS_QUERY_KINDS
};
#define IOS_QUERY_PER_KIND 2
#define IOS_QUERY_LINES    10
struct ios_query_log
{
    unsigned int lines;
    unsigned int count[IOS_QUERY_KINDS];
    uint64_t     callers[IOS_QUERY_KINDS][IOS_QUERY_PER_KIND];
};
int ios_query_log_due( struct ios_query_log *log, int kind, uint64_t caller );

/* "[vm] process <n> query <kind name>: <values> from <caller>"; values as listed above (3 for the
 * first three kinds, 2 for the others). Returns buf. */
char *ios_query_line( char *buf, size_t len, unsigned int process, int kind, const uint64_t *values,
                      const char *caller );

/* ---------- spec 09 item 17: the halving steer ----------
 *
 * A program that halves a refused reservation and retries (64 GB refused, then 32 GB) can take
 * most of what is free with the retry and fail later. After a no-address reservation of S >=
 * IOS_STEER_MIN fails with STATUS_NO_MEMORY, the process's next reservation, when it is a
 * no-address one of exactly S/2 (at least IOS_STEER_MIN) that would take more than half of the
 * free host bytes, is refused with STATUS_NO_MEMORY too; a refusal counts as a failure, so S/4
 * is checked the same way. Any other reservation ends the chain; calls without MEM_RESERVE
 * don't touch it.
 *
 * "eligible": a reservation the steer may look at: no address, no zero_bits or address
 * requirements, from a 64-bit process (never WoW64). ios_steer_refuse: whether to refuse this
 * one (enabled: PG_VM_STEER is "1"). ios_steer_note: after the call (or the refusal), with its
 * status. ios_steer_enabled: the switch from PG_VM_STEER's value (NULL: unset): off unless it
 * is exactly "1" (test build 116: a program that halves only once treats a refused half as
 * fatal). */
#define IOS_STEER_MIN       0x200000000ull   /* 8 GB */
#define IOS_STATUS_NO_MEMORY 0xc0000017u
struct ios_steer
{
    uint64_t expect;   /* the size the chain waits for (S/2), 0: none */
};
int ios_steer_enabled( const char *value );
int ios_steer_refuse( const struct ios_steer *steer, int enabled, int eligible, uint64_t size,
                      uint64_t free_bytes );
void ios_steer_note( struct ios_steer *steer, int eligible, int reserve, uint64_t size, uint32_t status );
/* "[vm] reserve <size> refused so the program retries smaller (free <GB> GB, largest <GB> GB)" */
char *ios_steer_line( char *buf, size_t len, uint64_t size, uint64_t free_bytes, uint64_t largest );

/* the named export of the PE image mapped at image (size bytes) with the highest address at or
 * below rva: 1 with its name (cut to len) and *offset = rva - its address, or 0 (none, or a
 * broken image; everything is bounds-checked; forwarders are left out) */
int ios_pe_nearest_export( const void *image, size_t size, uint32_t rva, char *name, size_t len,
                           uint32_t *offset );

/* Spec 09 round 6 item 8: the physical-memory figures every report gives, in pages of page_size
 * (4 KB). memsize: hw.memsize (0: not known; then the app's share stands in for it); app_avail:
 * what iOS lets this app still use (os_proc_available_memory; 0: not known, then all of it).
 * Available is never more than total. The commit limit (the page file) is the physical memory
 * plus one page, so a page file is never smaller than physical memory (upstream's rule for
 * programs that check it); committed is what isn't available. */
struct ios_mem_figures
{
    uint32_t total_pages;
    uint32_t avail_pages;
    uint32_t commit_limit;
    uint32_t committed;
};
void ios_mem_figures( uint64_t memsize, uint64_t app_avail, uint64_t page_size, struct ios_mem_figures *f );

/* Spec 09 round 7 item 9: a guard-page fault against a thread's stack. A 32-bit thread's stack
 * values (wow_teb) are guest addresses: its host addresses are them plus the guest window's base
 * (ios_wow_stack_host; base 0 without a window). ios_stack_guard: for a guard page at page (host)
 * and a stack [start, end) with guaranteed bytes kept for an overflow (host addresses), whether
 * the fault isn't the stack's (IOS_GUARD_NOT_STACK: STATUS_GUARD_PAGE_VIOLATION), grows it
 * (IOS_GUARD_GROW), or reaches the guaranteed space (IOS_GUARD_OVERFLOW: STATUS_STACK_OVERFLOW),
 * as upstream's is_inside_thread_stack / grow_thread_stack decide. ios_wow_stack_guest: the
 * guest value of a host address for wow_teb (StackLimit). */
#define IOS_GUARD_NOT_STACK 0
#define IOS_GUARD_GROW      1
#define IOS_GUARD_OVERFLOW  2
uint64_t ios_wow_stack_host( uint32_t guest, uint64_t base );
uint32_t ios_wow_stack_guest( uint64_t host, uint64_t base );
int ios_stack_guard( uint64_t page, uint64_t start, uint64_t end, uint64_t guaranteed, uint64_t host_page );

/* ---------- Part E4/E5: guest limits ---------- */

/* The ceiling reported to 32-bit code (exclusive): 4 GB, or 2 GB for an image without
 * IMAGE_FILE_LARGE_ADDRESS_AWARE when PG_LAA is "0". */
uint64_t ios_wow_ceiling( int large_address_aware, const char *env_laa );

/* Whether allocations try the low 2 GB first: an image without the flag that was given 4 GB,
 * unless PG_LAA_LOWFIRST is "0". */
int ios_wow_lowfirst( int large_address_aware, uint64_t ceiling, const char *env_lowfirst );

/* Translates an allocation's limits (inclusive high limit, 0: none). For a 32-bit process
 * (wow_base != 0) a high limit below 4 GB is a guest number: the range becomes
 * [wow_base + max(low, 64 KB), wow_base + min(high, ceiling - 1)]. For a 64-bit process a high limit
 * below the lowest address can't be met. Returns 0, or -1 when the request can't be met.
 * Limits that aren't guest numbers are left as they are. */
int ios_vm_translate_limits( uint64_t wow_base, uint64_t ceiling, uint64_t *low, uint64_t *high );

/* ---------- Part E2: guest window slots ---------- */

#define IOS_WIN_SLOTS 8

enum ios_win_state
{
    IOS_WIN_EMPTY,      /* no reservation */
    IOS_WIN_FREE,       /* reserved, unused (a torn-down window keeps its reservation) */
    IOS_WIN_RESERVED,   /* taken by a booting process, not bound to its PEB yet */
    IOS_WIN_BOUND,      /* bound to a live process's PEB */
    IOS_WIN_RELEASED,   /* its process ended; torn down when a slot is needed */
    IOS_WIN_ABANDONED,  /* never reused (a thread was left in it, or its process stopped being 32-bit) */
};

struct ios_win_slot
{
    int          state;     /* enum ios_win_state */
    uint64_t     base;      /* B; 0 while EMPTY */
    const void  *peb;       /* BOUND: the process's PEB */
    const void  *owner;     /* the process that took it (RESERVED, BOUND, RELEASED) */
};

struct ios_win_table
{
    struct ios_win_slot slot[IOS_WIN_SLOTS];
};

struct ios_win_ops
{
    void *ctx;
    /* any thread of the slot's old process left? (alive, suspended or parked) */
    int (*threads_left)( void *ctx, struct ios_win_slot *slot );
    /* alert those threads and wait up to 0.5 s; returns what threads_left says afterwards */
    int (*alert_and_wait)( void *ctx, struct ios_win_slot *slot );
    /* remove every view inside the window and put the reservation back; 0 on success */
    int (*teardown)( void *ctx, struct ios_win_slot *slot );
    /* reserve a new window, set slot->base; 0 on success */
    int (*reserve)( void *ctx, struct ios_win_slot *slot );
    /* a line for the log */
    void (*log)( void *ctx, const char *what, const struct ios_win_slot *slot );
};

/* Takes a slot for a booting 32-bit process: a FREE one, else a RELEASED one that can be torn
 * down (one with threads left is abandoned), else a new reservation. Returns the slot index,
 * or -1 if none can be had. The slot is RESERVED for owner. */
int ios_win_take( struct ios_win_table *t, const struct ios_win_ops *ops, const void *owner );

/* Binds the slot owner reserved to its PEB. Returns the index or -1. */
int ios_win_bind( struct ios_win_table *t, const void *owner, const void *peb );

/* The process ended: its slot becomes RELEASED (stops resolving for new bindings). */
int ios_win_release( struct ios_win_table *t, const void *owner );

/* The process stopped being 32-bit (Part E8): its slot is abandoned. */
int ios_win_abandon_owner( struct ios_win_table *t, const void *owner );

/* The bound window of a PEB, or 0. */
uint64_t ios_win_base_for_peb( const struct ios_win_table *t, const void *peb );

/* ---------- Part D: the fixed exe window ---------- */

struct ios_exewin
{
    uint64_t     base, size;      /* the window the app reserved; size 0: none */
    const void  *owner;           /* the occupant's process, or NULL */
    uint64_t     claim_base;      /* the occupant's image base */
    uint64_t     claim_size;      /* its size in host-page units (bytes, rounded) */
};

/* "<hex base>:<hex size>" (no 0x). Returns 0 and fills the window, or -1. */
int ios_exewin_parse( const char *env, struct ios_exewin *w );

/* Whether an image preferring base with this size lies inside the window. */
int ios_exewin_fits( const struct ios_exewin *w, uint64_t base, uint64_t size );

/* Claims the window for owner (0), or -1 when occupied, outside or the window doesn't exist. */
int ios_exewin_claim( struct ios_exewin *w, const void *owner, uint64_t base, uint64_t size,
                      uint64_t host_page );

/* Whether owner's claim is exactly this image (same host-page-rounded size). */
int ios_exewin_confirm( const struct ios_exewin *w, const void *owner, uint64_t base, uint64_t size,
                        uint64_t host_page );

/* Ends owner's claim: 1 (it was the occupant; *base, *size: what to put back), 0 otherwise. */
int ios_exewin_retire( struct ios_exewin *w, const void *owner, uint64_t *base, uint64_t *size );

/* ---------- clarification 12: the window may be several kernel regions ----------
 * The kernel splits a large reservation into entries of at most 128 MB, so the window the app
 * reserved with one call is checked as a walk: the first region at or below the base, each next
 * one starting exactly where the previous ended, each with current protection VM_PROT_NONE (0),
 * until they reach base + size. A failed query, a gap, another protection or more than
 * IOS_EXEWIN_MAX_REGIONS regions refuse the window. */

#define IOS_EXEWIN_MAX_REGIONS 64

/* Like vm_region_64: the region holding *addr, else the next one above it; on success (0)
 * *addr is its start, *size its size, *protection its current protection. Nonzero: the
 * kern_return_t (no region at or above *addr, for example). */
typedef int (*ios_region_query)( void *ctx, uint64_t *addr, uint64_t *size, int *protection );

enum ios_exewin_walk_result
{
    IOS_EXEWIN_WALK_OK,
    IOS_EXEWIN_WALK_QUERY_FAILED,   /* the query at `at` failed with kr */
    IOS_EXEWIN_WALK_GAP,            /* nothing at `at`: the next region is [next, next_end) */
    IOS_EXEWIN_WALK_PROTECTION,     /* region [next, next_end) isn't inaccessible */
    IOS_EXEWIN_WALK_TOO_MANY,       /* more than IOS_EXEWIN_MAX_REGIONS regions */
};

struct ios_exewin_walk
{
    int       result;       /* enum ios_exewin_walk_result */
    int       kr;           /* the failed query's kern_return_t, else 0 */
    unsigned  regions;      /* adjacent inaccessible regions found from the base */
    uint64_t  start, end;   /* what they cover (start = end = base: none) */
    int       protection;   /* the last region reported's protection; -1 when the last query failed */
    uint64_t  at;           /* where the walk stopped: the address asked last */
    uint64_t  next, next_end;   /* the last region reported (GAP, PROTECTION) */
};

/* Walks [base, base + size). Returns 0 when the window is accepted, -1 when refused; *walk
 * says how far the walk got either way. */
int ios_exewin_walk( uint64_t base, uint64_t size, ios_region_query query, void *ctx,
                     struct ios_exewin_walk *walk );

/* The boot line: "exe window check: kr 0, <n> regions 0x<start>-0x<end>, protection 0", and
 * for a refused window "; refused: <why>" after it. */
void ios_exewin_walk_describe( const struct ios_exewin_walk *walk, char *buf, size_t size );

/* ---------- Part C: dylib images ---------- */

/* The folder of a machine's dylibs: AMD64 (ARM64EC) from pe_dir, ARM64 from pe_dir_a64, else
 * (i386 and the rest) none. An empty variable counts as unset. */
const char *ios_dylib_dir( unsigned short machine, const char *pe_dir, const char *pe_dir_a64 );

/* "<dir>/lib<name>.dylib" with name the lower-case file name of the DLL path (Windows or unix
 * separators). Returns 0, or -1 if it doesn't fit or the name is empty. */
int ios_dylib_path( const char *dir, const char *dll_path, char *buf, size_t size );

/* Clarification 17: whether an image starts on Windows' 64 KB allocation granularity (a
 * program finding a DLL's base by stepping down 64 KB at a time to `MZ` relies on it) */
int ios_image_granular( const void *image );

/* Clarification 17: which image a mapping of a dylib's DLL registers. first_has_view: dyld's
 * mapping already has a view (C4: another process maps the DLL); first_no_own_view: dyld's
 * mapping isn't 64 KB aligned, so it never gets a view (set at first use). Returns
 * IOS_DYLIB_TAKE_FIRST (register dyld's mapping) or IOS_DYLIB_TAKE_INSTANCE (a fresh instance
 * from the app, which places it 64 KB aligned). */
#define IOS_DYLIB_TAKE_FIRST    0
#define IOS_DYLIB_TAKE_INSTANCE 1
int ios_dylib_take( int first_has_view, int first_no_own_view );

/* Clarification 18: whether a 64-bit main image whose preferred base lies in Part D's window
 * takes the window. characteristics: the file header's; dll_characteristics: the optional
 * header's; reloc_dir_size: the size of the relocation data directory (0: none). Returns 0 for
 * an image Windows would move anyway (relocations not stripped, a relocation directory, and both
 * DYNAMIC_BASE and HIGH_ENTROPY_VA): it goes the normal path away from its preferred base and the
 * window stays free. Returns 1 for every other image. */
int ios_image_wants_window( unsigned short characteristics, unsigned short dll_characteristics,
                            uint32_t reloc_dir_size );

/* Clarification 18: the size of the relocation data directory of the PE headers in hdr (len
 * bytes, from the start of the file). 0 when the headers are cut short or malformed, when the
 * optional header has no relocation entry, or when the entry is empty. Everything is
 * bounds-checked. */
uint32_t ios_pe_reloc_dir_size( const void *hdr, size_t len );

/* ---------- clarification 19: an image's header carries its actual base ----------
 * ios_header_copy_size: the size h of the header range that becomes an anonymous copy when an
 * instance's view is registered: SizeOfHeaders rounded up to the host page (a power of two), when
 * that is at most lowest_rva (the lowest section RVA; UINT32_MAX when there is no section), else
 * 0 (the headers share a host page with a section: they stay as they are). 0 for 0 headers. */
uint64_t ios_header_copy_size( uint32_t size_of_headers, uint64_t host_page, uint32_t lowest_rva );

/* The optional header's ImageBase of the PE headers in hdr (len bytes): PE32+ (8 bytes at offset
 * 24 of the optional header) or PE32 (4 bytes at offset 28). ios_pe_image_base returns 1 and
 * stores it in *base, ios_pe_set_image_base writes base (PE32: only a value below 4 GB) and
 * returns 1; both return 0 for cut-short or malformed headers. Everything is bounds-checked. */
int ios_pe_image_base( const void *hdr, size_t len, uint64_t *base );
int ios_pe_set_image_base( void *hdr, size_t len, uint64_t base );

/* Where addr lies in a registered dylib image [image, end) whose data starts at data, for Part
 * B's protection rule: IOS_PLACE_IMAGE_DATA for the anonymous header copy [image, header_end)
 * (header_copy set: data, never executable) and for the data, IOS_PLACE_IMAGE_CODE for the rest
 * below data (signed, never changes). *next: where that place ends (at most end). */
int ios_dylib_place( const char *addr, const char *image, const char *data, const char *end,
                     const char *header_end, int header_copy, const char **next );

/* Whether a request making [base, base + size) writable is refused: the range lies entirely in
 * the headers [image, header_end) of an image whose headers are not the copy (dyld's mapping, or
 * headers sharing a page with a section). They are signed text: the request can't take effect,
 * and a caller that wrote after a reported success would fault. */
int ios_header_write_refused( const char *base, size_t size, const char *image, const char *header_end,
                              int header_copy );

/* Clarification 4 (spec 18 Part B1): the address of the export `name` of the PE image mapped at
 * image (size bytes, headers included), or NULL. Everything is bounds-checked; forwarders give
 * NULL. Used for ntdll's `ios_teb_tsd_offset`. */
void *ios_pe_find_export( const void *image, size_t size, const char *name );

/* ---------- Part B: executable requests ---------- */

enum ios_exec_place
{
    IOS_PLACE_OTHER,        /* anywhere else */
    IOS_PLACE_IMAGE_CODE,   /* a signed image's headers and code */
    IOS_PLACE_IMAGE_DATA,   /* a signed image's data */
    IOS_PLACE_GUEST,        /* inside a 32-bit guest window */
};

/* The unix protection to apply for a request (PROT_* bits: 1 read, 2 write, 4 exec), or -1 for
 * "change nothing, report success" (signed code). *strip is set when PROT_EXEC was dropped. */
int ios_vm_exec_prot( int place, int unix_prot, int *strip );

/* ---------- clarifications 9 and 9a: which images their signed dylib replaces ----------
 * 9a first: an image with native ARM code (machine 0xaa64, or is_hybrid: ARM64X, or an x64
 * image with ARM64EC metadata, which is what the server's is_hybrid says) can only run from its
 * dylib on iOS, so it takes the dylib whatever its marker or path (the CPU modules xtajit.dll
 * and xtajit64.dll carry no Wine marker). Then 9, for images without native ARM code:
 * wine_builtin_marker (the server found Wine's "Wine builtin DLL" signature) or
 * loaded_as_builtin (the unix loader loads it as a builtin from the bundle's farms); anything
 * else with a builtin's name (a game's own D3DCompiler_47.dll) is mapped from its own file.
 * Sizes never decide. Returns 1 when Part C's dylib may replace the image (the dylib lookup then
 * decides whether there is one). */
int ios_image_takes_dylib( int wine_builtin_marker, int loaded_as_builtin, unsigned short machine,
                           int is_hybrid );

/* ---------- clarification 8: a DLL image's 64-bit machine against its process ----------
 * main_machine: the process's main image (0x8664 x64, 0xaa64 plain ARM64, 0x014c WoW64, 0 not
 * known yet); image_machine and is_hybrid (ARM64X/CHPE metadata) from the image's information.
 * A plain ARM64 process takes only 0xaa64 images; an x64 process 0x8664 images (the ARM64EC
 * builds) and 0xaa64 images that are hybrid. A WoW64 process refuses 0x8664 images that are
 * hybrid (ARM64EC, clarification 11) and leaves the rest to upstream. Anything else (an unknown
 * main image, an image that isn't 64-bit) is left to upstream. Returns 1 when the image may be
 * mapped, 0 to refuse it with STATUS_INVALID_IMAGE_FORMAT. */
int ios_image_fits_process( unsigned short main_machine, unsigned short image_machine, int is_hybrid );

/* ---------- clarification 10: no second instance in the same process ----------
 * A DLL that takes its dylib is the same DLL as a loaded one when both give the same dylib path
 * (ios_dylib_path: the file name, case-insensitive, in the machine's directory), whatever the
 * directory or spelling it was asked by. A view found at one of that dylib's instances is the
 * calling process's loaded copy when the view starts at the instance's image, is a dylib image
 * view (SEC_IMAGE and VPROT_SYSTEM) and belongs to the calling process (owner keys are never 0).
 * Returns 1 when that view is handed back instead of mapping a new instance. */
int ios_dylib_view_reusable( int starts_at_image, int is_dylib_view, const void *view_owner,
                             const void *owner );

/* ---------- clarification 13: allocation lines ----------
 * Which line a NtAllocateVirtualMemory(Ex) call of the process's own gets: FAILED for any
 * failure (status not 0); FIXED for MEM_RESERVE (0x2000) at a non-zero base, whatever the
 * result; NONE otherwise (a successful commit inside a reservation, a reservation anywhere). */
#define IOS_ALLOC_LOG_NONE   0
#define IOS_ALLOC_LOG_FAILED 1
#define IOS_ALLOC_LOG_FIXED  2
int ios_alloc_log_kind( uint32_t type, int base_given, uint32_t status );

/* Clarification 14 B: one allocation call as the log sees it (what the caller asked for; the
 * range only for the Ex call's address requirements) */
struct ios_alloc_event
{
    uint64_t base, size;
    uint32_t type, prot, status;
    uint64_t zero_bits;
    int      has_range;
    uint64_t range_low, range_high;
    uint64_t got, got_size;      /* what the caller has after the call */
};

/* A process's allocation log: the run of failures not written yet, and the lines written. A run
 * is consecutive failures with the same size, type, protection and status whose bases step by
 * the same amount (count 1: just `first`). Lines are counted when written: 512, then the 513th
 * is the suppression line, then nothing. The caller serialises calls on one log. */
#define IOS_ALLOC_LOG_CAP      512
#define IOS_ALLOC_RUN_MAX      4096
struct ios_alloc_log
{
    unsigned int           lines;
    unsigned int           count;   /* events in the run, 0: none */
    struct ios_alloc_event first;
    uint64_t               last;    /* the run's last base */
    int64_t                step;    /* base step, known once count >= 2 */
};

/* writes one line (no newline) */
typedef void (*ios_alloc_line_fn)( void *ctx, const char *line );

/* One allocation call of the process's own, of the kind ios_alloc_log_kind gave (every call,
 * NONE included: any call that doesn't continue the run ends it). A failure joins or starts the
 * run (written at IOS_ALLOC_RUN_MAX events); FIXED writes the run, then its `alloc at` line. */
void ios_alloc_log_event( struct ios_alloc_log *log, int kind, const struct ios_alloc_event *ev,
                          ios_alloc_line_fn out, void *ctx );

/* Writes the pending run, if any: clarification 13's line for a run of one, else
 * `alloc failed x<n>: bases <first>..<last> step <signed step> size .. type .. prot .. status ..` */
void ios_alloc_log_flush( struct ios_alloc_log *log, ios_alloc_line_fn out, void *ctx );

/* ---------- clarification 14 A: memory outside Wine's views ----------
 * For a 64-bit process, the answer to a query at base (page-aligned) that no view contains;
 * gap_end is where upstream's free answer ends (the next view, or the address-space limit).
 * wine_reserved: base lies in a range Wine reserved itself (its reserved areas, the exe window):
 * upstream's answer. Otherwise the host's region (vm_region_64 at base: the region holding it or
 * the next one above; host_found 0 when there is none):
 * - a host region holds base: reserved, from its start rounded down to 64 KB to its end rounded
 *   up, clipped to gap_end;
 * - else free up to the next host region's start rounded down to 64 KB, or gap_end if lower;
 *   when that leaves less than one 64 KB block from base rounded down, that block is in use:
 *   reserved from base rounded down to the host region's end rounded up (or to gap_end without
 *   one), clipped to gap_end.
 * Returns IOS_FREE_UPSTREAM, IOS_FREE_FREE or IOS_FREE_RESERVED, with alloc_base (reserved only)
 * and region_end. */
#define IOS_FREE_UPSTREAM 0
#define IOS_FREE_FREE     1
#define IOS_FREE_RESERVED 2
int ios_free_region_answer( uint64_t base, uint64_t gap_end, int wine_reserved, int host_found,
                            uint64_t host_start, uint64_t host_end, uint64_t *alloc_base,
                            uint64_t *region_end );

/* ---------- clarification 15: large memory events ----------
 * Whether a successful call of the process's own gets a `mem:` line. op: IOS_MEM_ALLOC (a
 * MEM_RESERVE with a base of 0), IOS_MEM_FREE (a MEM_RELEASE), IOS_MEM_MAP (a view of a section
 * that isn't an image), IOS_MEM_IMAGE (an image view mapped from its file), IOS_MEM_UNMAP (any
 * view); size is the range the call gives back. Images always, the others from 1 MB. */
#define IOS_MEM_ALLOC 1
#define IOS_MEM_FREE  2
#define IOS_MEM_MAP   3
#define IOS_MEM_IMAGE 4
#define IOS_MEM_UNMAP 5
#define IOS_MEM_EVENT_MIN 0x100000
int ios_mem_event_wanted( int op, uint64_t size );

/* The per-process line counter (zero at the start): IOS_MEM_LINE_WRITE for the first 256 lines,
 * IOS_MEM_LINE_SUPPRESS once (write `mem: further lines suppressed` instead), then
 * IOS_MEM_LINE_NONE. The caller serialises calls on one counter. */
#define IOS_MEM_EVENT_CAP     256
#define IOS_MEM_LINE_NONE     0
#define IOS_MEM_LINE_WRITE    1
#define IOS_MEM_LINE_SUPPRESS 2
int ios_mem_event_take( unsigned int *lines );

/* ---------- Part E4: what a 32-bit process's own window holds ----------
 * Only memory the guest asked for. A guest request reaches map_view with its range translated
 * into the window, [B + low, B + high]; a unix-side request with no guest limit (the shared data
 * page, kernel stacks, the unix side's own buffers) spans the whole address space and must not
 * land in the window: guest code would see it at a low address (the shared data page at B is
 * the program's NULL page) and could overwrite it. Returns whether a general allocation whose
 * requested range is [range_low, range_high) may be placed in the window [base, base + 4 GB). */
int ios_win_request_in_window( uint64_t base, uint64_t range_low, uint64_t range_high );

/* ---------- Part E4: modules named by guest address ---------- */

/* Whether a builtin registered at host address `registered` is the module a caller names as
 * `query`: the same address, or, for a 32-bit process (wow_base != 0), a guest address below
 * 4 GB whose host address in that process's window (wow_base + query) is the registered one.
 * WoW64 passes a 32-bit DLL's base as its guest address. */
int ios_module_match( uint64_t registered, uint64_t query, uint64_t wow_base );

/* ---------- clarification 7: shared image sections ---------- */

/* Whether a writable shared section [rva, rva + map_size) of an image may keep upstream's
 * shared mapping: only when it starts and ends on host pages, so it fills whole host pages of
 * its own (images have 4 KB section alignment, the host 16 KB pages). Otherwise it is mapped
 * like an ordinary writable section. */
int ios_shared_section_shareable( uint64_t rva, uint64_t map_size, uint64_t host_page );

/* ---------- clarification 1: low windows ---------- */

#define IOS_LOWWIN_SLOTS 64

/* Registers low base..low+size as an alias of real (owner NULL: every process). Lock-free
 * readers. Returns 0, or -1 when full. */
int ios_lowwin_add( uint64_t low, uint64_t size, uint64_t real, const void *owner );

/* Forgets every window of owner. */
void ios_lowwin_remove_owner( const void *owner );

/* The real address for addr: a window of peb or an owner-NULL one; with peb NULL any match.
 * 0 when none covers it. */
uint64_t ios_lowwin_lookup( uint64_t addr, const void *peb );

/* The same, returning the window's slot (or -1) and the real address in *real. */
int ios_lowwin_find( uint64_t addr, const void *peb, uint64_t *real );

/* Counts one access serviced through a window (spec 11 clarification 1); returns the count. */
unsigned int ios_lowwin_note_service( int slot );

/* Forgets everything (tests). */
void ios_lowwin_reset(void);

/* ---------- clarification 16: the address an image view's caller asked for ----------
 * ios_image_asked_base: the address NtMapViewOfSection of an image tries first, the caller's
 * rounded down to 64 KB (0: none asked). ios_image_asked_note: what the `mem: image` line adds for
 * a view not at its preferred base (", asked any" or ", asked 0x...", then ", limit 0x..." when
 * the call limited the address); an empty string for a view at its preferred base. Returns buf. */
uint64_t ios_image_asked_base( uint64_t asked );
char *ios_image_asked_note( char *buf, size_t len, uint64_t asked, uint64_t limit, uint64_t got,
                            uint64_t preferred );

#endif /* MYIOSDECK_IOS_VM_PURE_H */
