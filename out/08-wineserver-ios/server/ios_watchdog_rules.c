// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 clarification 13: the watchdog's decisions (see ios_watchdog_rules.h). No system calls.

#include <stddef.h>

#include "ios_watchdog_rules.h"

int ios_wd_check( struct ios_wd_state *st, unsigned long long now, unsigned long long count,
                  int in_flight, unsigned int fq_serial, unsigned long long fq_time,
                  unsigned int fq_acked, unsigned long long *ms )
{
    int actions = 0;

    *ms = 0;

    /* the whole app was paused (in the background): what the clock says about the loop then
     * is not a stall; start over from now */
    if (st->last_check && now - st->last_check >= IOS_WD_PAUSE_MS && count == st->last_count &&
        !st->stalled)
        st->last_change = now;
    if (!st->last_check) st->last_change = now;
    st->last_check = now;

    if (count != st->last_count)
    {
        if (st->stalled)
        {
            actions |= IOS_WD_RESUMED;
            *ms = now - st->last_change;
        }
        st->stalled = 0;
        st->last_count = count;
        st->last_change = now;
    }
    else if (!st->stalled && in_flight && now - st->last_change >= IOS_WD_STALL_MS)
    {
        actions |= IOS_WD_STALL;
        *ms = now - st->last_change;
        st->stalled = 1;   /* once per stall */
    }

    if (fq_serial && fq_serial != fq_acked && fq_serial != st->fq_dumped &&
        now >= fq_time && now - fq_time >= IOS_WD_FORCE_QUIT_MS)
    {
        actions |= IOS_WD_FORCE_QUIT;
        st->fq_dumped = fq_serial;  /* once per force quit */
    }
    return actions;
}

const char *ios_wd_esr_class( unsigned int esr )
{
    switch ((esr >> 26) & 0x3f)
    {
    case 0x00: return "unknown reason";
    case 0x07: return "SIMD/FP access";
    case 0x0e: return "illegal execution state";
    case 0x15: return "system call";
    case 0x18: return "system register access";
    case 0x20: return "instruction abort (lower EL)";
    case 0x21: return "instruction abort";
    case 0x22: return "pc alignment fault";
    case 0x24: return "data abort (lower EL)";
    case 0x25: return "data abort";
    case 0x26: return "sp alignment fault";
    case 0x2c: return "floating-point exception";
    case 0x3c: return "breakpoint instruction";
    default:   return NULL;
    }
}

int ios_wd_esr_is_fault( unsigned int esr )
{
    switch ((esr >> 26) & 0x3f)
    {
    case 0x0e: case 0x20: case 0x21: case 0x22: case 0x24: case 0x25: case 0x26: case 0x2c:
    case 0x3c:
        return 1;
    default:
        return 0;
    }
}

static unsigned int add_entry( unsigned long long *out, unsigned int n, unsigned int max,
                               unsigned long long addr )
{
    if (n < max && (!n || out[n - 1] != addr)) out[n++] = addr;
    return n;
}

unsigned int ios_wd_walk( unsigned long long pc, unsigned long long lr, unsigned long long fp,
                          unsigned long long sp, ios_wd_read_fn read, void *ctx,
                          unsigned long long *out, unsigned int max )
{
    unsigned long long record[2];   /* [0]: the caller's fp, [1]: the return address */
    unsigned int n = 0;

    if (!max) return 0;
    n = add_entry( out, n, max, pc );
    if (lr) n = add_entry( out, n, max, lr );

    while (n < max)
    {
        if (!fp || (fp & 7) || fp < sp) break;
        if (!read( ctx, fp, record, sizeof(record) )) break;
        if (!record[1]) break;
        n = add_entry( out, n, max, record[1] );
        if (record[0] <= fp) break;   /* frames grow towards higher addresses */
        fp = record[0];
    }
    return n;
}
