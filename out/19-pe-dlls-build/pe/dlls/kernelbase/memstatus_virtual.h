/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the MYIOSDECK author */

/*
 * Spec 19 A29 (with spec 09 item 16): the address space a 64-bit program can really use, as
 * GlobalMemoryStatusEx reports it. ntdll answers a Wine-private NtQuerySystemInformation class
 * with the free host bytes at boot (total) and now (available); this header repeats its number
 * and layout from interfaces/wine_unix_contract.h Section C (PGIOS_SYSTEM_ADDRESS_SPACE_INFORMATION,
 * struct pgios_address_space; the host tests check they agree) and decides whether the answer
 * replaces upstream's figures. Pure code shared by memory.c and the host tests.
 */

#ifndef MYIOSDECK_MEMSTATUS_VIRTUAL_H
#define MYIOSDECK_MEMSTATUS_VIRTUAL_H

#define MEMSTATUS_ADDRESS_SPACE_CLASS 1001

struct memstatus_address_space
{
    unsigned long long total_virtual;   /* bytes a 64-bit program can use in all */
    unsigned long long avail_virtual;   /* bytes free now */
};

/* Take the class's figures only from a successful answer of the right size that makes sense
 * (some space in all, no more available than in all); anything else keeps upstream's. */
static inline int memstatus_use_address_space( long status, unsigned long ret_len,
                                               const struct memstatus_address_space *space )
{
    return status == 0 && ret_len == sizeof(*space) && space->total_virtual &&
           space->avail_virtual <= space->total_virtual;
}

#endif /* MYIOSDECK_MEMSTATUS_VIRTUAL_H */
