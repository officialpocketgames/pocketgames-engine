// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 22 Part C5: the two Mach calls the end of a pseudo-process needs for a thread it left
// behind, on the app's own threads only (spec 00 B2): its run state, and suspending it for good
// (iOS can't end a thread from another thread). A thread is named by its Mach port name, the
// "unix tid" the server and the alert table know it by.

#if 0
#pragma makedep unix
#endif

#if defined(__APPLE__) && defined(WINE_IOS)

#include <mach/mach.h>
#include <mach/thread_info.h>

/* 1: blocked in the kernel (TH_STATE_WAITING), 0: any other state, -1: unknown (gone) */
int ios_mach_thread_waiting( unsigned int port )
{
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;

    if (!port) return -1;
    if (thread_info( (thread_act_t)port, THREAD_BASIC_INFO, (thread_info_t)&info, &count ) != KERN_SUCCESS)
        return -1;
    return info.run_state == TH_STATE_WAITING ? 1 : 0;
}

/* 0 when suspended */
int ios_mach_thread_suspend( unsigned int port )
{
    if (!port) return -1;
    return thread_suspend( (thread_act_t)port ) == KERN_SUCCESS ? 0 : -1;
}

/* spec 09 round 4 (1.1): the stack pointer of a (suspended) thread, and (item 14) its pc when pc
 * isn't NULL; 0 when they are read */
int ios_mach_thread_sp( unsigned int port, unsigned long long *sp, unsigned long long *pc )
{
#ifdef __aarch64__
    arm_thread_state64_t state;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;

    if (!port) return -1;
    if (thread_get_state( (thread_act_t)port, ARM_THREAD_STATE64, (thread_state_t)&state, &count ) != KERN_SUCCESS)
        return -1;
    *sp = arm_thread_state64_get_sp( state );
    if (pc) *pc = (unsigned long long)arm_thread_state64_get_pc( state );
    return 0;
#else
    (void)port;
    (void)sp;
    (void)pc;
    return -1;
#endif
}

#else

int ios_mach_thread_sp( unsigned int port, unsigned long long *sp, unsigned long long *pc )
{
    (void)port;
    (void)sp;
    (void)pc;
    return -1;
}

int ios_mach_thread_waiting( unsigned int port )
{
    (void)port;
    return -1;
}

int ios_mach_thread_suspend( unsigned int port )
{
    (void)port;
    return -1;
}

#endif
