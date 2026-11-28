// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 16 clarification N1: NtAlertMultipleThreadByThreadId alerts every valid id even when one
// is invalid, and returns the first error. run-host-tests.sh cuts the thread-id alert code (from
// "union tid_alert_entry" to the end of NtAlertThreadByThreadId) out of spec 09's
// ntdll-unix/sync.c into alert_fragment.c; this file includes it with WINE_IOS and USE_FUTEX
// defined, after fakes for the few calls it makes.

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

typedef int32_t LONG;
typedef uint32_t DWORD, ULONG;
typedef int BOOL;
typedef void *HANDLE;
typedef LONG NTSTATUS;
typedef int64_t timeout_t;
typedef union { struct { DWORD LowPart; LONG HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;

#define WINAPI
#define STATUS_SUCCESS     ((NTSTATUS)0x00000000)
#define STATUS_INVALID_CID ((NTSTATUS)0xc000000b)
#define TICKSPERSEC        10000000
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define TRACE(...) do { } while (0)
#define FIXME(...) do { } while (0)
#define ERR(...)   do { } while (0)
#define WINE_IOS  1
#define USE_FUTEX 1

static unsigned int wine_server_obj_handle( HANDLE handle )
{
    return (unsigned int)(uintptr_t)handle;
}
static HANDLE ULongToHandle( DWORD id )
{
    return (HANDLE)(uintptr_t)id;
}
static void *anon_mmap_alloc( size_t size, int prot )
{
    return mmap( NULL, size, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
}
static void *InterlockedCompareExchangePointer( void **dest, void *xchg, void *compare )
{
    __atomic_compare_exchange_n( dest, &compare, xchg, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST );
    return compare;
}
static LONG InterlockedExchange( LONG *dest, LONG val )
{
    return __atomic_exchange_n( dest, val, __ATOMIC_SEQ_CST );
}

static int wakes;
static int futex_wake_one( const LONG *addr )
{
    (void)addr;
    return ++wakes;
}
static int futex_wait( const LONG *addr, int val, struct timespec *timeout )
{
    (void)addr; (void)val; (void)timeout;
    return 0;
}

/* only referenced by the WINE_IOS helpers in the fragment, never called here */
static void ios_handle_poke(void) { }
struct fake_teb { struct { HANDLE UniqueThread; } ClientId; };
static struct fake_teb fake_teb;
static struct fake_teb *NtCurrentTeb(void) { return &fake_teb; }
static NTSTATUS NtQuerySystemTime( LARGE_INTEGER *time ) { time->QuadPart = 0; return STATUS_SUCCESS; }

void ios_alert_wake( DWORD tid );
NTSTATUS WINAPI NtAlertMultipleThreadByThreadId( HANDLE *tids, ULONG count, void *unk1, void *unk2 );
NTSTATUS WINAPI NtAlertThreadByThreadId( HANDLE tid );

#include "alert_fragment.c"

static LONG alerted( DWORD tid )
{
    union tid_alert_entry *entry = get_tid_alert_entry( ULongToHandle( tid ));
    return entry ? InterlockedExchange( &entry->futex, 0 ) : -1;
}

static HANDLE h( DWORD tid )
{
    return ULongToHandle( tid );
}

int main(void)
{
    /* the first id of block 4096, one past tid_alert_blocks[] */
    DWORD past = (DWORD)((ARRAY_SIZE(tid_alert_blocks) * TID_ALERT_BLOCK_SIZE + 1) * 4);
    DWORD last = past - 4;   /* the last id that has a block */
    HANDLE all_good[3] = { h( 8 ), h( 12 ), h( 400 ) };
    HANDLE one_bad[5] = { h( 8 ), h( 0 ), h( 12 ), h( past ), h( 400 ) };
    HANDLE bad_first[2] = { h( past ), h( 16 ) };

    /* all valid: everyone alerted, success */
    CHECK_EQ( NtAlertMultipleThreadByThreadId( all_good, 3, NULL, NULL ), STATUS_SUCCESS );
    CHECK_EQ( alerted( 8 ), 1 );
    CHECK_EQ( alerted( 12 ), 1 );
    CHECK_EQ( alerted( 400 ), 1 );

    /* bad ids in the middle: every valid one is still alerted, the first error comes back */
    CHECK_EQ( NtAlertMultipleThreadByThreadId( one_bad, 5, NULL, NULL ), STATUS_INVALID_CID );
    CHECK_EQ( alerted( 8 ), 1 );
    CHECK_EQ( alerted( 12 ), 1 );
    CHECK_EQ( alerted( 400 ), 1 );

    /* a bad id first */
    CHECK_EQ( NtAlertMultipleThreadByThreadId( bad_first, 2, NULL, NULL ), STATUS_INVALID_CID );
    CHECK_EQ( alerted( 16 ), 1 );

    /* the bounds: block 4095 exists, block 4096 does not (upstream let it through) */
    CHECK( is_alert_tid_valid( h( last )));
    CHECK( !is_alert_tid_valid( h( past )));
    CHECK_EQ( NtAlertThreadByThreadId( h( past )), STATUS_INVALID_CID );
    CHECK_EQ( NtAlertThreadByThreadId( h( last )), STATUS_SUCCESS );
    CHECK_EQ( alerted( last ), 1 );
    CHECK( !is_alert_tid_valid( h( 0 )));

    /* an empty batch */
    CHECK_EQ( NtAlertMultipleThreadByThreadId( NULL, 0, NULL, NULL ), STATUS_SUCCESS );
    CHECK( wakes > 0 );
    return check_done( "test_alert_batch" );
}
