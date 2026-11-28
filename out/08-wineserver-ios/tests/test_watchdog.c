// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 clarification 13: host tests for the server-loop watchdog's decisions
// (server/ios_watchdog_rules.c) with a fake clock, and for its arm64 frame walk with a fake
// stack. The thread, thread_get_state and dladdr parts need the device (TESTS.md).

#include <stdio.h>
#include <string.h>

#include "ios_watchdog_rules.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { failures++; \
    fprintf( stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond ); } } while (0)

/* the watchdog's own 250 ms checks from `from` to `to` (inclusive) with a fixed loop counter;
 * returns the OR of the actions and the time of the first non-zero one */
static int run_checks( struct ios_wd_state *st, unsigned long long from, unsigned long long to,
                       unsigned long long count, int in_flight, unsigned int fq_serial,
                       unsigned long long fq_time, unsigned int fq_acked,
                       unsigned long long *first_at, unsigned long long *first_ms, int *times )
{
    unsigned long long t, ms;
    int all = 0, a;

    *first_at = 0;
    *first_ms = 0;
    *times = 0;
    for (t = from; t <= to; t += 250)
    {
        a = ios_wd_check( st, t, count, in_flight, fq_serial, fq_time, fq_acked, &ms );
        if (a)
        {
            if (!*first_at) { *first_at = t; *first_ms = ms; }
            (*times)++;
        }
        all |= a;
    }
    return all;
}

static void test_turning_loop_is_quiet(void)
{
    struct ios_wd_state st;
    unsigned long long t, ms;
    int a = 0;

    memset( &st, 0, sizeof(st) );
    for (t = 250; t <= 20000; t += 250) a |= ios_wd_check( &st, t, t / 250, 1, 0, 0, 0, &ms );
    CHECK( a == 0 );
}

static void test_stall_once_then_resumed(void)
{
    struct ios_wd_state st;
    unsigned long long at, ms;
    int a, times;

    memset( &st, 0, sizeof(st) );
    /* turning until 1000 ms */
    a = run_checks( &st, 250, 1000, 0, 1, 0, 0, 0, &at, &ms, &times );
    (void)a;
    ios_wd_check( &st, 1000, 7, 1, 0, 0, 0, &ms );   /* the last turn seen at 1000 */

    /* still from 1000 with a request in flight: one stall line at 3000, nothing after */
    a = run_checks( &st, 1250, 6000, 7, 1, 0, 0, 0, &at, &ms, &times );
    CHECK( a == IOS_WD_STALL );
    CHECK( times == 1 );
    CHECK( at == 3000 );
    CHECK( ms == 2000 );

    /* the loop turns again at 6250: "resumed after 5250 ms" */
    a = ios_wd_check( &st, 6250, 8, 1, 0, 0, 0, &ms );
    CHECK( a == IOS_WD_RESUMED );
    CHECK( ms == 5250 );

    /* and is quiet while it keeps turning */
    a = ios_wd_check( &st, 6500, 9, 1, 0, 0, 0, &ms );
    CHECK( a == 0 );
}

static void test_no_request_no_stall(void)
{
    struct ios_wd_state st;
    unsigned long long at, ms;
    int a, times;

    memset( &st, 0, sizeof(st) );
    ios_wd_check( &st, 250, 3, 0, 0, 0, 0, &ms );
    a = run_checks( &st, 500, 8000, 3, 0, 0, 0, 0, &at, &ms, &times );
    CHECK( a == 0 );
    /* a request starts while the loop is still: the stall is counted from the last turn */
    a = ios_wd_check( &st, 8250, 3, 1, 0, 0, 0, &ms );
    CHECK( a == IOS_WD_STALL );
    CHECK( ms == 8000 );
}

static void test_app_pause_is_not_a_stall(void)
{
    struct ios_wd_state st;
    unsigned long long at, ms;
    int a, times;

    memset( &st, 0, sizeof(st) );
    ios_wd_check( &st, 1000, 5, 1, 0, 0, 0, &ms );
    /* the app was in the background for 9 s: the next check comes late */
    a = ios_wd_check( &st, 10000, 5, 1, 0, 0, 0, &ms );
    CHECK( a == 0 );
    /* from now on a real stall still counts: 2 s after the pause */
    a = run_checks( &st, 10250, 13000, 5, 1, 0, 0, 0, &at, &ms, &times );
    CHECK( a == IOS_WD_STALL );
    CHECK( at == 12000 );
    CHECK( times == 1 );
}

static void test_force_quit_not_acknowledged(void)
{
    struct ios_wd_state st;
    unsigned long long at, ms;
    int a, times;

    memset( &st, 0, sizeof(st) );
    /* force quit 1 asked for at 2000 and never taken (the loop is stuck) */
    a = run_checks( &st, 250, 5000, 4, 0, 1, 2000, 0, &at, &ms, &times );
    CHECK( a == IOS_WD_FORCE_QUIT );
    CHECK( at == 3000 );
    CHECK( times == 1 );

    /* a second one gets its own dump */
    a = run_checks( &st, 5250, 8000, 4, 0, 2, 6000, 0, &at, &ms, &times );
    CHECK( a == IOS_WD_FORCE_QUIT );
    CHECK( at == 7000 );
    CHECK( times == 1 );

    /* one the loop takes in time: nothing */
    memset( &st, 0, sizeof(st) );
    a = run_checks( &st, 250, 1500, 4, 0, 1, 1000, 0, &at, &ms, &times );
    CHECK( a == 0 );
    a = run_checks( &st, 1750, 5000, 4, 0, 1, 1000, 1, &at, &ms, &times );
    CHECK( a == 0 );

    /* none asked for yet (serial 0): nothing */
    memset( &st, 0, sizeof(st) );
    a = run_checks( &st, 250, 5000, 4, 0, 0, 0, 0, &at, &ms, &times );
    CHECK( a == 0 );
}

/* ---- the frame walk on a fake stack ---- */

struct fake_mem
{
    unsigned long long base;
    unsigned long long words[64];
    int reads;
};

static int fake_read( void *ctx, unsigned long long addr, void *buf, unsigned int size )
{
    struct fake_mem *m = ctx;

    m->reads++;
    if (addr < m->base || addr + size > m->base + sizeof(m->words)) return 0;
    memcpy( buf, (char *)m->words + (addr - m->base), size );
    return 1;
}

static void set_record( struct fake_mem *m, unsigned long long fp, unsigned long long next,
                        unsigned long long ret )
{
    m->words[(fp - m->base) / 8] = next;
    m->words[(fp - m->base) / 8 + 1] = ret;
}

static void test_walk(void)
{
    struct fake_mem m;
    unsigned long long out[8];
    unsigned int n;

    memset( &m, 0, sizeof(m) );
    m.base = 0x10000;
    set_record( &m, 0x10010, 0x10040, 0xaaa1 );
    set_record( &m, 0x10040, 0x10080, 0xaaa2 );
    set_record( &m, 0x10080, 0, 0xaaa3 );       /* the outermost frame: caller fp 0 */

    n = ios_wd_walk( 0x5000, 0x6000, 0x10010, 0x10000, fake_read, &m, out, 8 );
    CHECK( n == 5 );
    CHECK( out[0] == 0x5000 && out[1] == 0x6000 && out[2] == 0xaaa1 && out[3] == 0xaaa2 &&
           out[4] == 0xaaa3 );

    /* a non-leaf function: lr is the first record's return address and is not repeated */
    n = ios_wd_walk( 0x5000, 0xaaa1, 0x10010, 0x10000, fake_read, &m, out, 8 );
    CHECK( n == 4 );
    CHECK( out[1] == 0xaaa1 && out[2] == 0xaaa2 );

    /* max entries */
    n = ios_wd_walk( 0x5000, 0x6000, 0x10010, 0x10000, fake_read, &m, out, 3 );
    CHECK( n == 3 && out[2] == 0xaaa1 );
    CHECK( ios_wd_walk( 0x5000, 0x6000, 0x10010, 0x10000, fake_read, &m, out, 0 ) == 0 );

    /* a misaligned, null or below-sp fp: pc and lr only, no read */
    m.reads = 0;
    CHECK( ios_wd_walk( 0x5000, 0x6000, 0x10014, 0x10000, fake_read, &m, out, 8 ) == 2 );
    CHECK( ios_wd_walk( 0x5000, 0x6000, 0, 0x10000, fake_read, &m, out, 8 ) == 2 );
    CHECK( ios_wd_walk( 0x5000, 0x6000, 0x10010, 0x10020, fake_read, &m, out, 8 ) == 2 );
    CHECK( m.reads == 0 );

    /* an unreadable fp stops the walk */
    CHECK( ios_wd_walk( 0x5000, 0x6000, 0x90000, 0x10000, fake_read, &m, out, 8 ) == 2 );

    /* a loop in the chain ends it */
    set_record( &m, 0x10040, 0x10040, 0xaaa2 );
    n = ios_wd_walk( 0x5000, 0x6000, 0x10010, 0x10000, fake_read, &m, out, 8 );
    CHECK( n == 4 && out[3] == 0xaaa2 );

    /* a null return address ends it */
    set_record( &m, 0x10040, 0x10080, 0 );
    n = ios_wd_walk( 0x5000, 0x6000, 0x10010, 0x10000, fake_read, &m, out, 8 );
    CHECK( n == 3 );

    /* no lr (0): not listed */
    n = ios_wd_walk( 0x5000, 0, 0, 0x10000, fake_read, &m, out, 8 );
    CHECK( n == 1 && out[0] == 0x5000 );
}

/* item 14: the exception syndrome says whether the stall is a fault loop */
static void test_esr_class(void)
{
    /* a translation fault on a load from EL0 (EC 0x24, ISS DFSC 0x07): build 109's NULL queue */
    CHECK( !strcmp( ios_wd_esr_class( 0x92000007u ), "data abort (lower EL)" ) );
    CHECK( ios_wd_esr_is_fault( 0x92000007u ) );
    CHECK( ios_wd_esr_is_fault( 0x96000045u ) );                   /* EC 0x25 */
    CHECK( ios_wd_esr_is_fault( 0x82000006u ) );                   /* EC 0x20 instruction abort */
    CHECK( ios_wd_esr_is_fault( 0xf2000001u ) );                   /* EC 0x3c brk */
    CHECK( ios_wd_esr_is_fault( 0x8a000000u ) );                   /* EC 0x22 pc alignment */
    /* a system call: the thread is waiting in the kernel, not faulting */
    CHECK( !strcmp( ios_wd_esr_class( 0x56000080u ), "system call" ) );
    CHECK( !ios_wd_esr_is_fault( 0x56000080u ) );
    /* none yet, and a class without a name */
    CHECK( !strcmp( ios_wd_esr_class( 0 ), "unknown reason" ) );
    CHECK( !ios_wd_esr_is_fault( 0 ) );
    CHECK( ios_wd_esr_class( 0x04000000u ) == NULL );              /* EC 0x01 (WFI/WFE) */
    CHECK( !ios_wd_esr_is_fault( 0x04000000u ) );
}

int main(void)
{
    test_esr_class();
    test_turning_loop_is_quiet();
    test_stall_once_then_resumed();
    test_no_request_no_stall();
    test_app_pause_is_not_a_stall();
    test_force_quit_not_acknowledged();
    test_walk();

    if (failures)
    {
        fprintf( stderr, "test_watchdog: %d failure(s)\n", failures );
        return 1;
    }
    printf( "test_watchdog: all passed\n" );
    return 0;
}
