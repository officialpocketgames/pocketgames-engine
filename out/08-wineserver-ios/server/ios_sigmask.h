// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 item 14 (build 109): the signal mask of the server thread (and of its watchdog).
//
// Asynchronous signals stay blocked there: the Windows threads' handlers assume a Windows thread
// (Part B2). The synchronous ones, which a fault or abort raises on the faulting thread itself,
// stay unblocked: blocked, a SIGSEGV stayed pending, ntdll's Mach exception server answered
// KERN_FAILURE (not a Windows thread) and the faulting load ran again forever. Unblocked, a
// server bug ends in a logged crash.

#ifndef MYIOSDECK_SERVER_IOS_SIGMASK_H
#define MYIOSDECK_SERVER_IOS_SIGMASK_H

#include <signal.h>

/* the mask: every signal but SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP and SIGABRT */
extern void ios_server_sigmask( sigset_t *set );
/* 1 for the signals ios_server_sigmask leaves unblocked */
extern int ios_server_signal_is_sync( int sig );
/* set the calling thread's mask to ios_server_sigmask (SIG_SETMASK: a synchronous signal the
 * creating thread had blocked is unblocked too); 0 on success */
extern int ios_apply_server_sigmask(void);

#endif /* MYIOSDECK_SERVER_IOS_SIGMASK_H */
