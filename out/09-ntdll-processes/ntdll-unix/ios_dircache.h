// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 09 round 8 item 12: a cache of directories' case-folded entry names, so that looking up a
// name that isn't there (on a case-sensitive volume) costs a stat of the directory and a hash
// lookup instead of reading the whole directory (find_file_in_dir in file.c). Plain POSIX
// (openat, fdopendir, readdir, fstatat), no Wine headers: the host tests use it as it is.
//
// A directory is keyed by its device and inode, filled by one full read, and used only while its
// mtime and ctime are unchanged (any create, delete or rename in it changes both, whoever makes
// it: another process, the server, ntdll). ntdll's own creates, renames and deletes also forget
// the directory at once. The names are folded by the caller's function (ntdll: the UTF-16 that
// find_file_in_dir compares, upper-cased per unit as wcsnicmp does), and of several entries with
// the same folded name the first one read wins, as the first match of today's scan does.

#ifndef MYIOSDECK_IOS_DIRCACHE_H
#define MYIOSDECK_IOS_DIRCACHE_H

#include <stddef.h>
#include <stdint.h>

#define IOS_DC_NOT_FOUND  0
#define IOS_DC_FOUND      1
#define IOS_DC_UNCACHED  (-1)   /* no answer: the caller scans as before */

/* name (one directory entry, NUL-terminated) to folded units in out (at most max); returns how
 * many, or a value <= 0 for a name no lookup can match */
typedef int (*ios_dc_fold_fn)( const char *name, uint16_t *out, int max );

/* the fold, and the bounds (0: 4096 directories, 64 MB); a directory needing more than an
 * eighth of max_bytes is never cached */
void ios_dircache_config( ios_dc_fold_fn fold, unsigned int max_dirs, size_t max_bytes );

/* Looks up the folded name key[0..keylen) in the directory dir (relative to root_fd, as openat
 * takes it). IOS_DC_FOUND copies the entry's real name to real (when it fits); IOS_DC_NOT_FOUND
 * means no entry folds to it; IOS_DC_UNCACHED means no answer (not configured, the directory
 * can't be read or changed while it was read, or is too large). */
int ios_dircache_find( int root_fd, const char *dir, const uint16_t *key, int keylen, char *real, size_t size );

/* ntdll created, renamed or deleted something in a directory: forget it. The first form names
 * the directory (relative to root_fd); the second an entry's path (its parent is forgotten). */
void ios_dircache_forget_dir( int root_fd, const char *dir );
void ios_dircache_forget_parent( const char *path );

struct ios_dircache_stats
{
    unsigned int dirs;      /* cached now */
    uint64_t     bytes;     /* their memory */
    uint64_t     lookups;   /* ios_dircache_find calls */
    uint64_t     hits;      /* answered from a cached, unchanged directory */
    uint64_t     reads;     /* full reads of a directory to fill it */
    uint64_t     evicted;   /* dropped for the bounds */
};
void ios_dircache_get_stats( struct ios_dircache_stats *s );

/* tests: everything forgotten, the counters zeroed */
void ios_dircache_reset( void );

#endif /* MYIOSDECK_IOS_DIRCACHE_H */
