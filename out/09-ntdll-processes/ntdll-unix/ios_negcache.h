// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 09 item 13: a cache of full NT paths that weren't found, so a program asking again for a
// file that isn't there is answered before any system call (the full lookup makes 8-10 path
// stats on the way to item 12's directory cache). Plain C and pthreads: the host tests use it as
// it is (ios_negcache.c).
//
// The key is the NT path folded as the lookup compares names (ntdll: ntdll_towupper per unit),
// with flags for what changes the answer (opening a reparse point itself). An entry says "not
// found" with its status (STATUS_OBJECT_NAME_NOT_FOUND or STATUS_OBJECT_PATH_NOT_FOUND) and is
// used for ttl_ms (2 s) after it was found missing, so a file another program creates is seen
// within that time. ntdll's own creates, renames and links forget the path and every path under
// it at once (a folder that appears brings its contents). Bounded, least recently used out.

#ifndef MYIOSDECK_IOS_NEGCACHE_H
#define MYIOSDECK_IOS_NEGCACHE_H

#include <stdint.h>

#define IOS_NEGCACHE_MAX_KEY 1024   /* longer paths aren't cached */

/* 0: 16384 entries, 2000 ms */
void ios_negcache_config( unsigned int max_entries, unsigned int ttl_ms );

/* 1 and *status when key (len units, with flags) was found missing less than ttl_ms before
 * now_ms; else 0 (an expired entry goes) */
int ios_negcache_find( unsigned int flags, const uint16_t *key, int len, uint64_t now_ms, unsigned int *status );

/* the lookup of key ended with status (a not-found one) at now_ms */
void ios_negcache_add( unsigned int flags, const uint16_t *key, int len, unsigned int status, uint64_t now_ms );

/* a path appeared: forget it and every path under it ("<key>\..."), whatever their flags */
void ios_negcache_forget_prefix( const uint16_t *key, int len );

/* forget everything (a change that can't be named by an absolute path) */
void ios_negcache_forget_all( void );

struct ios_negcache_stats
{
    unsigned int entries;
    uint64_t     lookups;
    uint64_t     hits;
    uint64_t     expired;
    uint64_t     evicted;
    uint64_t     forgotten;
};
void ios_negcache_get_stats( struct ios_negcache_stats *s );

/* tests */
void ios_negcache_reset( void );

#endif /* MYIOSDECK_IOS_NEGCACHE_H */
