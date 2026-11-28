// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 08 clarification 13 (build 108): a watchdog for the in-process server thread.
//
// The main loop bumps a counter each turn and the request dispatcher records the request in
// flight. A separate thread looks every 250 ms. When the counter hasn't moved for 2 s while a
// request is in flight it logs, once per stall, the request, the client, how long it has been,
// and the server thread's backtrace (thread_get_state and a walk of the frame-record chain) with
// module+offset per frame; when the loop turns again it logs how long the stall lasted. A force
// quit the loop hasn't taken within 1 s gets the same dump. The decisions are in
// ios_watchdog_rules.c (host-tested).
//
// The server thread is held (thread_suspend) only while its registers and stack are read with
// kernel calls; nothing that could take a lock runs until it is resumed. The raw addresses are
// logged before they are looked up with dladdr, in case the server thread is stuck holding the
// loader's lock.

#include "config.h"

#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <mach/mach.h>
#include <mach/thread_act.h>
#include <mach/vm_map.h>

#include "ios_server.h"
#include "ios_sigmask.h"
#include "ios_watchdog_rules.h"

#define CHECK_INTERVAL_US  250000
#define MAX_FRAMES         32

static unsigned long long loop_count;      /* bumped by the main loop every turn */
static int                req_in_flight;   /* a request handler runs */
static int                req_code;
static unsigned int       req_tid, req_pid;
static unsigned long long req_start;       /* ms */
static unsigned int       server_port;     /* the server thread's Mach port; 0 before the start */
static unsigned int       fq_serial, fq_acked;
static unsigned long long fq_time;         /* ms */

static unsigned long long now_ms(void)
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return (unsigned long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- fed by the server thread and by wineserver_kill_programs ---- */

void ios_wd_loop_turn(void)
{
    __atomic_add_fetch( &loop_count, 1, __ATOMIC_RELAXED );
}

void ios_wd_request_begin( int req, unsigned int tid, unsigned int pid )
{
    __atomic_store_n( &req_code, req, __ATOMIC_RELAXED );
    __atomic_store_n( &req_tid, tid, __ATOMIC_RELAXED );
    __atomic_store_n( &req_pid, pid, __ATOMIC_RELAXED );
    __atomic_store_n( &req_start, now_ms(), __ATOMIC_RELAXED );
    __atomic_store_n( &req_in_flight, 1, __ATOMIC_RELEASE );
}

void ios_wd_request_end(void)
{
    __atomic_store_n( &req_in_flight, 0, __ATOMIC_RELEASE );
}

void ios_wd_force_quit_asked( unsigned int serial )
{
    __atomic_store_n( &fq_time, now_ms(), __ATOMIC_RELAXED );
    __atomic_store_n( &fq_serial, serial, __ATOMIC_RELEASE );
}

void ios_wd_force_quit_taken( unsigned int serial )
{
    __atomic_store_n( &fq_acked, serial, __ATOMIC_RELEASE );
}

/* ---- the dump ---- */

static int read_memory( void *ctx, unsigned long long addr, void *buf, unsigned int size )
{
    vm_size_t got = 0;

    (void)ctx;
    return vm_read_overwrite( mach_task_self(), (vm_address_t)addr, size, (vm_address_t)buf,
                              &got ) == KERN_SUCCESS && got == size;
}

static void log_request( const char *why, unsigned long long ms )
{
    if (__atomic_load_n( &req_in_flight, __ATOMIC_ACQUIRE ))
    {
        int req = __atomic_load_n( &req_code, __ATOMIC_RELAXED );
        unsigned long long start = __atomic_load_n( &req_start, __ATOMIC_RELAXED );

        ws_log( "watchdog: %s: request %d %s from thread %04x of process %04x, in flight %llu ms; "
                "loop still for %llu ms", why, req, ios_request_name( req ),
                __atomic_load_n( &req_tid, __ATOMIC_RELAXED ),
                __atomic_load_n( &req_pid, __ATOMIC_RELAXED ), now_ms() - start, ms );
    }
    else ws_log( "watchdog: %s: no request in flight; loop still for %llu ms", why, ms );
}

static void log_frame( unsigned int i, unsigned long long addr )
{
    Dl_info info;

    if (dladdr( (const void *)(uintptr_t)addr, &info ) && info.dli_fname)
    {
        const char *module = strrchr( info.dli_fname, '/' );
        module = module ? module + 1 : info.dli_fname;
        if (info.dli_sname && info.dli_saddr)
            ws_log( "watchdog:   #%-2u 0x%llx %s+0x%llx (%s+0x%llx)", i, addr, module,
                    addr - (unsigned long long)(uintptr_t)info.dli_fbase, info.dli_sname,
                    addr - (unsigned long long)(uintptr_t)info.dli_saddr );
        else
            ws_log( "watchdog:   #%-2u 0x%llx %s+0x%llx", i, addr, module,
                    addr - (unsigned long long)(uintptr_t)info.dli_fbase );
    }
    else ws_log( "watchdog:   #%-2u 0x%llx (no module)", i, addr );
}

static void dump_server_thread(void)
{
    thread_act_t port = __atomic_load_n( &server_port, __ATOMIC_ACQUIRE );
    unsigned long long frames[MAX_FRAMES];
    arm_thread_state64_t state;
    arm_exception_state64_t exc;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    mach_msg_type_number_t exc_count = ARM_EXCEPTION_STATE64_COUNT;
    kern_return_t kr, exc_kr = KERN_FAILURE;
    char line[MAX_FRAMES * 19 + 1];
    const char *kind;
    unsigned int n = 0, i;
    size_t len = 0;

    if (!port)
    {
        ws_log( "watchdog: no server thread known" );
        return;
    }
    if ((kr = thread_suspend( port )) != KERN_SUCCESS)
    {
        ws_log( "watchdog: thread_suspend of the server thread failed: %d", kr );
        return;
    }
    /* held: only kernel calls until thread_resume */
    kr = thread_get_state( port, ARM_THREAD_STATE64, (thread_state_t)&state, &count );
    if (kr == KERN_SUCCESS)
        n = ios_wd_walk( (unsigned long long)arm_thread_state64_get_pc( state ),
                         (unsigned long long)arm_thread_state64_get_lr( state ),
                         (unsigned long long)arm_thread_state64_get_fp( state ),
                         (unsigned long long)arm_thread_state64_get_sp( state ),
                         read_memory, NULL, frames, MAX_FRAMES );
    /* item 14: the last exception (far, esr), so a stall that is a fault loop says so */
    exc_kr = thread_get_state( port, ARM_EXCEPTION_STATE64, (thread_state_t)&exc, &exc_count );
    thread_resume( port );

    if (kr != KERN_SUCCESS)
    {
        ws_log( "watchdog: thread_get_state of the server thread failed: %d", kr );
        return;
    }

    if (exc_kr == KERN_SUCCESS)
    {
        char ec[16];

        if (!(kind = ios_wd_esr_class( exc.__esr )))
        {
            snprintf( ec, sizeof(ec), "EC 0x%02x", (exc.__esr >> 26) & 0x3f );
            kind = ec;
        }
        ws_log( "watchdog: server thread pc 0x%llx x0 0x%llx; last exception: far 0x%llx esr 0x%08x (%s)%s",
                (unsigned long long)arm_thread_state64_get_pc( state ),
                (unsigned long long)state.__x[0], (unsigned long long)exc.__far, exc.__esr, kind,
                ios_wd_esr_is_fault( exc.__esr ) ? ": a fault; a stall with the same pc in every dump "
                "is the thread re-running a faulting instruction" : "" );
    }
    else
        ws_log( "watchdog: server thread pc 0x%llx x0 0x%llx; exception state not read: %d",
                (unsigned long long)arm_thread_state64_get_pc( state ),
                (unsigned long long)state.__x[0], exc_kr );

    /* the raw addresses first: looking them up can block if the server holds the loader lock */
    line[0] = 0;
    for (i = 0; i < n && len < sizeof(line) - 20; i++)
        len += snprintf( line + len, sizeof(line) - len, " 0x%llx", frames[i] );
    ws_log( "watchdog: server thread backtrace (%u frames):%s", n, line );
    for (i = 0; i < n; i++) log_frame( i, frames[i] );
}

/* ---- the thread ---- */

static void *watchdog_thread( void *arg )
{
    struct ios_wd_state st;

    (void)arg;
    /* the Windows threads' signal handlers assume a Windows thread; the server thread's mask
     * (item 14: synchronous signals unblocked, so a fault here can't spin either) */
    ios_apply_server_sigmask();
    pthread_setname_np( "wineserver-watchdog" );
    memset( &st, 0, sizeof(st) );

    for (;;)
    {
        unsigned long long ms;
        int actions;

        usleep( CHECK_INTERVAL_US );
        actions = ios_wd_check( &st, now_ms(), __atomic_load_n( &loop_count, __ATOMIC_RELAXED ),
                                __atomic_load_n( &req_in_flight, __ATOMIC_ACQUIRE ),
                                __atomic_load_n( &fq_serial, __ATOMIC_ACQUIRE ),
                                __atomic_load_n( &fq_time, __ATOMIC_RELAXED ),
                                __atomic_load_n( &fq_acked, __ATOMIC_ACQUIRE ), &ms );

        if (actions & IOS_WD_RESUMED)
            ws_log( "watchdog: server loop resumed after %llu ms", ms );
        if (actions & IOS_WD_STALL)
        {
            log_request( "server loop stalled", ms );
            dump_server_thread();
        }
        if (actions & IOS_WD_FORCE_QUIT)
        {
            ws_log( "watchdog: force quit %u not taken by the server loop after %llu ms",
                    __atomic_load_n( &fq_serial, __ATOMIC_RELAXED ),
                    now_ms() - __atomic_load_n( &fq_time, __ATOMIC_RELAXED ));
            log_request( "force quit not acknowledged", now_ms() - st.last_change );
            dump_server_thread();
        }
    }
    return NULL;
}

static void create_watchdog(void)
{
    pthread_attr_t attr;
    pthread_t thread;

    pthread_attr_init( &attr );
    pthread_attr_setdetachstate( &attr, PTHREAD_CREATE_DETACHED );
    pthread_attr_set_qos_class_np( &attr, QOS_CLASS_UTILITY, 0 );
    if (pthread_create( &thread, &attr, watchdog_thread, NULL ))
        ws_log( "watchdog: thread not started" );
    pthread_attr_destroy( &attr );
}

/* every wineserver_main, on the server thread (the app may use a new thread per run) */
void ios_watchdog_start(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;

    __atomic_store_n( &server_port, (unsigned int)pthread_mach_thread_np( pthread_self() ), __ATOMIC_RELEASE );
    pthread_once( &once, create_watchdog );
}
