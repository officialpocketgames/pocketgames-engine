// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 item 14: the server thread's signal mask (see ios_sigmask.h).

#include <pthread.h>
#include <signal.h>

#include "ios_sigmask.h"

static const int sync_signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT };

int ios_server_signal_is_sync( int sig )
{
    unsigned int i;

    for (i = 0; i < sizeof(sync_signals) / sizeof(sync_signals[0]); i++)
        if (sync_signals[i] == sig) return 1;
    return 0;
}

void ios_server_sigmask( sigset_t *set )
{
    unsigned int i;

    sigfillset( set );
    for (i = 0; i < sizeof(sync_signals) / sizeof(sync_signals[0]); i++)
        sigdelset( set, sync_signals[i] );
}

int ios_apply_server_sigmask(void)
{
    sigset_t set;

    ios_server_sigmask( &set );
    return pthread_sigmask( SIG_SETMASK, &set, NULL );
}
