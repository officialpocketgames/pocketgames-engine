// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 16 clarification N1: a host stress test of pe/dlls/ntdll/sync.c's RtlWaitOnAddress,
// RtlWakeAddressAll and RtlWakeAddressSingle. run-host-tests.sh cuts those functions (from
// "struct futex_entry" to the end of RtlWakeAddressSingle) out of the PE file into
// futex_fragment.c, which this file includes after the few Windows types and calls they use.
//
// Many threads make timed waits (1 ms) on a few addresses while others wake them, all or one.
// After every wait, a waiter overwrites the stack where its queue entry was with 0xe8 bytes, as
// a returning thread reusing its frame does. A waker that still touched an entry after its
// waiter left would read that: a tid that is no thread's (counted) or a next pointer of 0xe8...
// (a crash). The fake list_remove makes wakers pause between clearing an entry's addr and
// unlinking it, which is the window the clarification describes. Checked: no bad tid, no crash
// or hang (alarm), every bucket empty and well-formed at the end, every waiter's wait counted.

#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

/* ---- the Windows types and macros the fragment uses ---- */

typedef int32_t LONG;
typedef uint32_t DWORD, ULONG;
typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint64_t ULONG64;
typedef uintptr_t ULONG_PTR, DWORD_PTR, SIZE_T;
typedef int BOOL;
typedef void *HANDLE;
typedef LONG NTSTATUS;
typedef int SYSTEM_INFORMATION_CLASS;
typedef union { struct { DWORD LowPart; LONG HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;

#define WINAPI
#define TRUE  1
#define FALSE 0
#define STATUS_SUCCESS            ((NTSTATUS)0x00000000)
#define STATUS_ALERTED            ((NTSTATUS)0x00000101)
#define STATUS_TIMEOUT            ((NTSTATUS)0x00000102)
#define STATUS_INVALID_PARAMETER  ((NTSTATUS)0xc000000d)
#define STATUS_INVALID_CID        ((NTSTATUS)0xc000000b)
#define STATUS_INVALID_INFO_CLASS ((NTSTATUS)0xc0000003)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define C_ASSERT(e) _Static_assert( e, #e )
#define TRACE(...) do { } while (0)

static inline LONG InterlockedCompareExchange( LONG *dest, LONG xchg, LONG compare )
{
    __atomic_compare_exchange_n( dest, &compare, xchg, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST );
    return compare;
}
static inline LONG InterlockedExchange( LONG *dest, LONG val )
{
    return __atomic_exchange_n( dest, val, __ATOMIC_SEQ_CST );
}
static inline void *InterlockedCompareExchangePointer( void **dest, void *xchg, void *compare )
{
    __atomic_compare_exchange_n( dest, &compare, xchg, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST );
    return compare;
}
static inline void *ReadPointerAcquire( void **src )
{
    return __atomic_load_n( src, __ATOMIC_ACQUIRE );
}
static inline void YieldProcessor(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

static const char *debugstr_timeout( const LARGE_INTEGER *timeout )
{
    (void)timeout;
    return "";
}

/* ---- a list as wine/list.h's, with a pause in the wakers' list_remove ---- */

struct list { struct list *next, *prev; };

#define LIST_ENTRY( elem, type, field ) ((type *)((char *)(elem) - offsetof( type, field )))
#define LIST_FOR_EACH_ENTRY( elem, list, type, field ) \
    for ((elem) = LIST_ENTRY( (list)->next, type, field ); &(elem)->field != (list); \
         (elem) = LIST_ENTRY( (elem)->field.next, type, field ))
#define LIST_FOR_EACH_ENTRY_SAFE( cursor, cursor2, list, type, field ) \
    for ((cursor) = LIST_ENTRY( (list)->next, type, field ), \
         (cursor2) = LIST_ENTRY( (cursor)->field.next, type, field ); \
         &(cursor)->field != (list); \
         (cursor) = (cursor2), (cursor2) = LIST_ENTRY( (cursor)->field.next, type, field ))

static _Thread_local int is_waker;

static inline void list_init( struct list *list )
{
    list->next = list->prev = list;
}
static inline void list_add_tail( struct list *list, struct list *elem )
{
    elem->next = list;
    elem->prev = list->prev;
    list->prev->next = elem;
    list->prev = elem;
}
static inline void list_remove( struct list *elem )
{
    if (is_waker)   /* the window between "addr = NULL" and the unlink */
    {
        int i;
        for (i = 0; i < 64; i++) YieldProcessor();
        if (rand() % 8 == 0) sched_yield();
    }
    elem->next->prev = elem->prev;
    elem->prev->next = elem->next;
}

/* ---- the fake alerts: one flag per thread, ids 1..MAX_THREADS ---- */

#define MAX_THREADS 32

static uint32_t alert_flag[MAX_THREADS + 1];
static _Thread_local DWORD my_tid;
static long bad_alerts;

static DWORD GetCurrentThreadId(void)
{
    return my_tid;
}

static NTSTATUS NtAlertThreadByThreadId( HANDLE tid )
{
    ULONG_PTR id = (ULONG_PTR)tid;

    if (!id || id > MAX_THREADS)
    {
        __atomic_add_fetch( &bad_alerts, 1, __ATOMIC_RELAXED );
        return STATUS_INVALID_CID;
    }
    __atomic_store_n( &alert_flag[id], 1, __ATOMIC_SEQ_CST );
    syscall( SYS_futex, &alert_flag[id], FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0 );
    return STATUS_SUCCESS;
}

static NTSTATUS NtAlertMultipleThreadByThreadId( HANDLE *tids, ULONG count, void *unk1, void *unk2 )
{
    NTSTATUS ret = STATUS_SUCCESS, r;
    ULONG i;

    (void)unk1; (void)unk2;
    for (i = 0; i < count; i++)
        if ((r = NtAlertThreadByThreadId( tids[i] )) && !ret) ret = r;
    return ret;
}

static NTSTATUS NtWaitForAlertByThreadId( const void *address, const LARGE_INTEGER *timeout )
{
    uint32_t *flag = &alert_flag[my_tid];
    struct timespec end, now, left;
    int64_t ns = timeout ? -timeout->QuadPart * 100 : 0;

    (void)address;
    clock_gettime( CLOCK_MONOTONIC, &end );
    end.tv_sec += ns / 1000000000;
    end.tv_nsec += ns % 1000000000;
    if (end.tv_nsec >= 1000000000) { end.tv_sec++; end.tv_nsec -= 1000000000; }
    for (;;)
    {
        if (__atomic_exchange_n( flag, 0, __ATOMIC_SEQ_CST )) return STATUS_ALERTED;
        if (timeout)
        {
            clock_gettime( CLOCK_MONOTONIC, &now );
            left.tv_sec = end.tv_sec - now.tv_sec;
            left.tv_nsec = end.tv_nsec - now.tv_nsec;
            if (left.tv_nsec < 0) { left.tv_sec--; left.tv_nsec += 1000000000; }
            if (left.tv_sec < 0) return STATUS_TIMEOUT;
            syscall( SYS_futex, flag, FUTEX_WAIT_PRIVATE, 0, &left, NULL, 0 );
        }
        else syscall( SYS_futex, flag, FUTEX_WAIT_PRIVATE, 0, NULL, NULL, 0 );
    }
}

/* the unix side's shared table (spec 17 D4), so the 64-bit path is the one tested */
static struct { void *next, *prev; LONG lock; } shared_queues[256];

static NTSTATUS NtQuerySystemInformation( SYSTEM_INFORMATION_CLASS class, void *info, ULONG size, ULONG *ret_size )
{
    (void)ret_size;
    if (class != 0xf00d || size != sizeof(void *)) return STATUS_INVALID_INFO_CLASS;
    *(void **)info = shared_queues;
    return STATUS_SUCCESS;
}

/* ---- the code under test ---- */

#ifndef _WIN64
#define _WIN64 1
#endif
#include "futex_fragment.c"

/* ---- the stress run ---- */

#define WAITERS  12
#define WAKERS   4
#define ROUNDS   4000
#define ADDRS    6

static LONG words[ADDRS * 8];   /* spread: some share a bucket ((addr >> 4) % 256), some don't */
static int stop_flag;
static long waits_done, wakes_done;

static LONG *word_at( unsigned int i )
{
    return &words[(i % ADDRS) * 4];   /* 16 bytes apart: neighbouring buckets */
}

/* overwrite the stack below the caller, where RtlWaitOnAddress's frame was */
static void __attribute__((noinline)) scribble(void)
{
    volatile unsigned char buf[2048];
    memset( (void *)buf, 0xe8, sizeof(buf) );
    __asm__ __volatile__( "" : : "r"(buf) : "memory" );
}

static void *waiter_main( void *arg )
{
    unsigned int i, seed = (unsigned int)(uintptr_t)arg;
    LARGE_INTEGER timeout;
    LONG zero = 0;

    my_tid = (DWORD)(uintptr_t)arg;
    timeout.QuadPart = -10000;   /* 1 ms */
    for (i = 0; i < ROUNDS; i++)
    {
        RtlWaitOnAddress( word_at( seed + i ), &zero, sizeof(LONG), &timeout );
        scribble();
        __atomic_add_fetch( &waits_done, 1, __ATOMIC_RELAXED );
    }
    return NULL;
}

static void *waker_main( void *arg )
{
    unsigned int i = 0;

    my_tid = (DWORD)(uintptr_t)arg;
    is_waker = 1;
    while (!__atomic_load_n( &stop_flag, __ATOMIC_ACQUIRE ))
    {
        if (i % 3) RtlWakeAddressSingle( word_at( i ));
        else RtlWakeAddressAll( word_at( i ));
        i++;
        __atomic_add_fetch( &wakes_done, 1, __ATOMIC_RELAXED );
    }
    return NULL;
}

static void check_buckets(void)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(shared_queues); i++)
    {
        struct list *head = (struct list *)&shared_queues[i];
        CHECK_EQ( shared_queues[i].lock, 0 );
        if (!head->next) continue;   /* never used */
        CHECK( head->next == head && head->prev == head );
    }
}

/* the waiter's own paths without wakers: a value that differs, a timeout, a bad size */
static void test_basics(void)
{
    LARGE_INTEGER timeout;
    LONG value = 5, cmp = 4, same = 5;

    my_tid = 31;
    timeout.QuadPart = -10000;
    CHECK_EQ( RtlWaitOnAddress( &value, &cmp, sizeof(value), &timeout ), STATUS_SUCCESS );
    CHECK_EQ( RtlWaitOnAddress( &value, &same, sizeof(value), &timeout ), STATUS_TIMEOUT );
    CHECK_EQ( RtlWaitOnAddress( &value, &same, 3, &timeout ), STATUS_INVALID_PARAMETER );
    /* an alert left over from an earlier waker is a spurious wake: success */
    NtAlertThreadByThreadId( (HANDLE)(ULONG_PTR)31 );
    CHECK_EQ( RtlWaitOnAddress( &value, &same, sizeof(value), &timeout ), STATUS_SUCCESS );
    check_buckets();
}

int main(void)
{
    pthread_t waiters[WAITERS], wakers[WAKERS];
    unsigned int i;

    alarm( 120 );   /* a thread dying in the bucket's spin lock hangs everyone else */
    test_basics();

    for (i = 0; i < WAITERS; i++) pthread_create( &waiters[i], NULL, waiter_main, (void *)(uintptr_t)(i + 1) );
    for (i = 0; i < WAKERS; i++) pthread_create( &wakers[i], NULL, waker_main, (void *)(uintptr_t)(WAITERS + 1 + i) );
    for (i = 0; i < WAITERS; i++) pthread_join( waiters[i], NULL );
    __atomic_store_n( &stop_flag, 1, __ATOMIC_RELEASE );
    for (i = 0; i < WAKERS; i++) pthread_join( wakers[i], NULL );

    CHECK_EQ( waits_done, (long)WAITERS * ROUNDS );
    CHECK( wakes_done > 0 );
    CHECK_EQ( bad_alerts, 0 );
    check_buckets();
    printf( "test_futex_queue: %ld waits, %ld wakes, %ld bad alerts\n", waits_done, wakes_done, bad_alerts );
    return check_done( "test_futex_queue" );
}
