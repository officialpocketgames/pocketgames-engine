// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 clarification 13 (build 108): the decisions of the server-loop watchdog as plain
// functions, so the host test drives the same code with a fake clock and a fake stack.
// ios_watchdog.c (Darwin) feeds them the loop counter, the request in flight, the force-quit
// serials and the server thread's registers and memory.

#ifndef MYIOSDECK_SERVER_IOS_WATCHDOG_RULES_H
#define MYIOSDECK_SERVER_IOS_WATCHDOG_RULES_H

#define IOS_WD_STALL_MS       2000  /* the loop hasn't turned this long with a request in flight */
#define IOS_WD_FORCE_QUIT_MS  1000  /* a force quit not taken by the loop this long */
#define IOS_WD_PAUSE_MS       1000  /* a gap this long between two checks: the app was paused */

/* what a check asks the caller to log */
#define IOS_WD_STALL       0x1   /* the stall line and the server thread's backtrace */
#define IOS_WD_RESUMED     0x2   /* "resumed after N ms" */
#define IOS_WD_FORCE_QUIT  0x4   /* a force quit not acknowledged: the same dump */

struct ios_wd_state
{
    unsigned long long last_count;   /* the loop counter last seen */
    unsigned long long last_change;  /* when it last changed (ms) */
    unsigned long long last_check;   /* when the previous check ran (ms); 0 before the first */
    int                stalled;      /* a stall was logged and the loop hasn't turned since */
    unsigned int       fq_dumped;    /* serial of the last force quit dumped */
};

/* One check. count: the loop counter; in_flight: a request handler is running; fq_serial /
 * fq_time: the latest force quit and when it was asked for (ms); fq_acked: the serial the loop
 * has taken. *ms gets the stall's length for IOS_WD_STALL and IOS_WD_RESUMED. Returns the
 * IOS_WD_* bits to log (0: nothing). */
extern int ios_wd_check( struct ios_wd_state *st, unsigned long long now, unsigned long long count,
                         int in_flight, unsigned int fq_serial, unsigned long long fq_time,
                         unsigned int fq_acked, unsigned long long *ms );

/* Reads size bytes at addr of the stopped thread's memory into buf; 0 on failure. */
typedef int (*ios_wd_read_fn)( void *ctx, unsigned long long addr, void *buf, unsigned int size );

/* An arm64 backtrace from a thread's pc, lr, fp and sp: pc first, then lr, then the return
 * address of every frame record on the fp chain ([fp] = caller's fp, [fp+8] = return address).
 * The walk stops at a null, misaligned, decreasing or unreadable fp, a null return address, or
 * max entries; an entry equal to the one before it is not repeated. Returns the count. */
extern unsigned int ios_wd_walk( unsigned long long pc, unsigned long long lr, unsigned long long fp,
                                 unsigned long long sp, ios_wd_read_fn read, void *ctx,
                                 unsigned long long *out, unsigned int max );

/* Item 14 (build 109): what the exception syndrome (ESR_EL1 as ARM_EXCEPTION_STATE64 gives it)
 * of the thread's last exception says, from its exception class (bits 31:26, Arm ARM D17.2.37):
 * a name ("data abort", "instruction abort", "system call", ...), or NULL for a class this
 * doesn't name. */
extern const char *ios_wd_esr_class( unsigned int esr );
/* 1 if that exception was a fault (an abort, an alignment fault or a breakpoint): a stall whose
 * pc sits at such a fault is a fault loop, not a wait */
extern int ios_wd_esr_is_fault( unsigned int esr );

#endif /* MYIOSDECK_SERVER_IOS_WATCHDOG_RULES_H */
