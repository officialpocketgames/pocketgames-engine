// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 item 14 (build 109): the server thread's signal mask (server/ios_sigmask.c).
//   - SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP and SIGABRT are not in it, every other signal is;
//   - applied on a thread whose creator blocked everything, it unblocks the synchronous ones;
//   - on that thread a raised SIGSEGV reaches its handler at once, a raised SIGUSR1 stays
//     pending (as a SIGSEGV did in build 109, where the faulting load then ran again forever).
// Linux signals stand in for Darwin's here; the numbers differ, the mask rules don't.

#define _POSIX_C_SOURCE 200809L

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "ios_sigmask.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { failures++; \
    fprintf( stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond ); } } while (0)

static const int sync_signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT };
static const int async_signals[] = { SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGUSR1, SIGUSR2,
                                     SIGALRM, SIGCHLD, SIGPIPE, SIGIO };

static void test_mask_contents(void)
{
    sigset_t set;
    unsigned int i;

    ios_server_sigmask( &set );
    for (i = 0; i < sizeof(sync_signals) / sizeof(sync_signals[0]); i++)
    {
        CHECK( !sigismember( &set, sync_signals[i] ) );
        CHECK( ios_server_signal_is_sync( sync_signals[i] ) );
    }
    for (i = 0; i < sizeof(async_signals) / sizeof(async_signals[0]); i++)
    {
        CHECK( sigismember( &set, async_signals[i] ) == 1 );
        CHECK( !ios_server_signal_is_sync( async_signals[i] ) );
    }
}

static volatile sig_atomic_t segv_seen;

static void on_segv( int sig )
{
    (void)sig;
    segv_seen = 1;
}

static void *server_like_thread( void *arg )
{
    sigset_t now, pending;
    unsigned int i;
    int sig;

    (void)arg;
    CHECK( ios_apply_server_sigmask() == 0 );

    CHECK( pthread_sigmask( SIG_SETMASK, NULL, &now ) == 0 );
    for (i = 0; i < sizeof(sync_signals) / sizeof(sync_signals[0]); i++)
        CHECK( !sigismember( &now, sync_signals[i] ) );
    for (i = 0; i < sizeof(async_signals) / sizeof(async_signals[0]); i++)
        CHECK( sigismember( &now, async_signals[i] ) == 1 );

    /* a synchronous signal raised on this thread is delivered, not left pending */
    segv_seen = 0;
    raise( SIGSEGV );
    CHECK( segv_seen );
    sigemptyset( &pending );
    sigpending( &pending );
    CHECK( !sigismember( &pending, SIGSEGV ) );

    /* an asynchronous one stays pending on this thread */
    pthread_kill( pthread_self(), SIGUSR1 );
    sigemptyset( &pending );
    sigpending( &pending );
    CHECK( sigismember( &pending, SIGUSR1 ) == 1 );
    sigemptyset( &now );
    sigaddset( &now, SIGUSR1 );
    CHECK( sigwait( &now, &sig ) == 0 && sig == SIGUSR1 );   /* take it back */
    return NULL;
}

static void test_applied_on_a_thread(void)
{
    struct sigaction sa;
    sigset_t all, old;
    pthread_t thread;

    memset( &sa, 0, sizeof(sa) );
    sa.sa_handler = on_segv;
    sigemptyset( &sa.sa_mask );
    sigaction( SIGSEGV, &sa, NULL );

    /* the creating thread blocks everything, as the app's thread that starts the server may */
    sigfillset( &all );
    pthread_sigmask( SIG_SETMASK, &all, &old );
    CHECK( pthread_create( &thread, NULL, server_like_thread, NULL ) == 0 );
    pthread_join( thread, NULL );
    pthread_sigmask( SIG_SETMASK, &old, NULL );

    sa.sa_handler = SIG_DFL;
    sigaction( SIGSEGV, &sa, NULL );
}

int main(void)
{
    test_mask_contents();
    test_applied_on_a_thread();

    if (failures)
    {
        fprintf( stderr, "test_sigmask: %d failure(s)\n", failures );
        return 1;
    }
    printf( "test_sigmask: all passed\n" );
    return 0;
}
