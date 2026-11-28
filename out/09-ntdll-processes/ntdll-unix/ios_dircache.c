// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 09 round 8 item 12: the directory name cache (see ios_dircache.h).

#if !defined(__APPLE__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ios_dircache.h"

#ifdef __APPLE__
#define DC_MTIME(st) ((st)->st_mtimespec)
#define DC_CTIME(st) ((st)->st_ctimespec)
#else
#define DC_MTIME(st) ((st)->st_mtim)
#define DC_CTIME(st) ((st)->st_ctim)
#endif

#define DC_BUCKETS   1024
#define DC_KEY_MAX   260    /* folded units of one name; ntdll's names have at most 255 */

struct dc_dir
{
    struct dc_dir *next;           /* bucket chain */
    uint64_t       dev, ino;
    int64_t        mtime_s, mtime_ns, ctime_s, ctime_ns;
    uint64_t       tick;           /* last use */
    int            keep;           /* 0: changed too recently to trust its times; not kept */
    size_t         bytes;
    uint32_t       count;
    uint32_t       hash_mask;      /* hash table size - 1 */
    uint32_t      *slots;          /* entry index + 1; 0: empty */
    uint32_t      *key_off;        /* into keys */
    uint16_t      *key_len;
    uint32_t      *name_off;       /* into names */
    uint16_t      *keys;
    char          *names;
};

static pthread_mutex_t dc_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct dc_dir *buckets[DC_BUCKETS];
static ios_dc_fold_fn dc_fold;
static unsigned int dc_max_dirs = 4096;
static size_t dc_max_bytes = 64u << 20;
static uint64_t dc_tick;
static struct ios_dircache_stats dc_stats;

void ios_dircache_config( ios_dc_fold_fn fold, unsigned int max_dirs, size_t max_bytes )
{
    pthread_mutex_lock( &dc_mutex );
    dc_fold = fold;
    dc_max_dirs = max_dirs ? max_dirs : 4096;
    dc_max_bytes = max_bytes ? max_bytes : (64u << 20);
    pthread_mutex_unlock( &dc_mutex );
}

static void free_dir( struct dc_dir *d )
{
    if (!d) return;
    free( d->slots );
    free( d->key_off );
    free( d->key_len );
    free( d->name_off );
    free( d->keys );
    free( d->names );
    free( d );
}

static unsigned int bucket_of( uint64_t dev, uint64_t ino )
{
    return (unsigned int)((ino * 0x9e3779b97f4a7c15ull) ^ dev) & (DC_BUCKETS - 1);
}

static uint32_t key_hash( const uint16_t *key, int len )
{
    uint32_t h = 2166136261u;
    int i;

    for (i = 0; i < len; i++) h = (h ^ key[i]) * 16777619u;
    return h;
}

/* dc_mutex held */
static struct dc_dir *find_dir( uint64_t dev, uint64_t ino, struct dc_dir ***link_ret )
{
    struct dc_dir **link = &buckets[bucket_of( dev, ino )];

    for (; *link; link = &(*link)->next)
        if ((*link)->dev == dev && (*link)->ino == ino)
        {
            if (link_ret) *link_ret = link;
            return *link;
        }
    return NULL;
}

/* dc_mutex held */
static void unlink_dir( struct dc_dir **link )
{
    struct dc_dir *d = *link;

    *link = d->next;
    dc_stats.dirs--;
    dc_stats.bytes -= d->bytes;
    free_dir( d );
}

static int same_times( const struct dc_dir *d, const struct stat *st )
{
    return d->mtime_s == (int64_t)DC_MTIME(st).tv_sec && d->mtime_ns == (int64_t)DC_MTIME(st).tv_nsec &&
           d->ctime_s == (int64_t)DC_CTIME(st).tv_sec && d->ctime_ns == (int64_t)DC_CTIME(st).tv_nsec;
}

/* the entry folding to key, as an index, or -1 */
static int lookup_key( const struct dc_dir *d, const uint16_t *key, int keylen )
{
    uint32_t i = key_hash( key, keylen ) & d->hash_mask, idx;

    while ((idx = d->slots[i]))
    {
        idx--;
        if (d->key_len[idx] == keylen && !memcmp( d->keys + d->key_off[idx], key, keylen * sizeof(*key) ))
            return (int)idx;
        i = (i + 1) & d->hash_mask;
    }
    return -1;
}

static int grow( void **ptr, size_t *cap, size_t need, size_t unit )
{
    void *p;
    size_t n = *cap ? *cap : 64;

    if (need <= *cap) return 1;
    while (n < need) n *= 2;
    if (!(p = realloc( *ptr, n * unit ))) return 0;
    *ptr = p;
    *cap = n;
    return 1;
}

/* one full read of the directory, outside dc_mutex; NULL when it can't be cached */
static struct dc_dir *read_dir( int root_fd, const char *dir, ios_dc_fold_fn fold, size_t max_bytes )
{
    struct dc_dir *d;
    struct stat before, after;
    struct dirent *de;
    DIR *dp;
    uint16_t buf[DC_KEY_MAX];
    size_t keys_cap = 0, names_cap = 0, idx_cap = 0, keys_used = 0, names_used = 0, cap_names, size;
    uint32_t i;
    int fd, n, ok = 1;

    if ((fd = openat( root_fd, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1) return NULL;
    if (fstat( fd, &before ) || !(dp = fdopendir( fd )))
    {
        close( fd );
        return NULL;
    }
    if (!(d = calloc( 1, sizeof(*d) )))
    {
        closedir( dp );
        return NULL;
    }
    while (ok && (de = readdir( dp )))
    {
        size_t len = strlen( de->d_name ) + 1;

        if ((n = fold( de->d_name, buf, DC_KEY_MAX )) <= 0) continue;
        if (n > DC_KEY_MAX) n = DC_KEY_MAX;
        cap_names = idx_cap;
        ok = grow( (void **)&d->keys, &keys_cap, keys_used + n, sizeof(*d->keys) ) &&
             grow( (void **)&d->names, &names_cap, names_used + len, 1 ) &&
             grow( (void **)&d->key_off, &idx_cap, d->count + 1, sizeof(*d->key_off) );
        if (ok && idx_cap != cap_names)
        {
            /* the three per-entry arrays grow together */
            void *a = realloc( d->key_len, idx_cap * sizeof(*d->key_len) );
            void *b = a ? realloc( d->name_off, idx_cap * sizeof(*d->name_off) ) : NULL;

            if (a) d->key_len = a;
            if (b) d->name_off = b;
            ok = a && b;
        }
        if (!ok) break;
        memcpy( d->keys + keys_used, buf, n * sizeof(*buf) );
        memcpy( d->names + names_used, de->d_name, len );
        d->key_off[d->count] = (uint32_t)keys_used;
        d->key_len[d->count] = (uint16_t)n;
        d->name_off[d->count] = (uint32_t)names_used;
        keys_used += n;
        names_used += len;
        d->count++;
        if (keys_used * 2 + names_used + d->count * 18 > max_bytes / 8) ok = 0;   /* too large */
    }
    /* a change while it was read: not cached (the next use reads it again) */
    if (ok && (fstat( dirfd( dp ), &after ) || DC_MTIME(&after).tv_sec != DC_MTIME(&before).tv_sec ||
               DC_MTIME(&after).tv_nsec != DC_MTIME(&before).tv_nsec ||
               DC_CTIME(&after).tv_sec != DC_CTIME(&before).tv_sec ||
               DC_CTIME(&after).tv_nsec != DC_CTIME(&before).tv_nsec))
        ok = 0;
    closedir( dp );

    size = 16;
    while (ok && size < (size_t)d->count * 2) size *= 2;
    if (ok && !(d->slots = calloc( size, sizeof(*d->slots) ))) ok = 0;
    if (!ok)
    {
        free_dir( d );
        return NULL;
    }
    d->hash_mask = (uint32_t)size - 1;
    for (i = 0; i < d->count; i++)
    {
        const uint16_t *key = d->keys + d->key_off[i];
        uint32_t s;

        if (lookup_key( d, key, d->key_len[i] ) != -1) continue;   /* the first one read wins */
        for (s = key_hash( key, d->key_len[i] ) & d->hash_mask; d->slots[s]; s = (s + 1) & d->hash_mask) ;
        d->slots[s] = i + 1;
    }
    d->dev = before.st_dev;
    d->ino = before.st_ino;
    d->mtime_s = DC_MTIME(&before).tv_sec;
    d->mtime_ns = DC_MTIME(&before).tv_nsec;
    d->ctime_s = DC_CTIME(&before).tv_sec;
    d->ctime_ns = DC_CTIME(&before).tv_nsec;
    /* a change in the same clock tick as a later one would leave the times as they are (coarse
     * file system clocks): a directory changed in the last 100 ms is answered from, not kept */
    {
        struct timespec now;
        int64_t changed_ms = d->ctime_s * 1000 + d->ctime_ns / 1000000, now_ms;

        if (d->mtime_s * 1000 + d->mtime_ns / 1000000 > changed_ms)
            changed_ms = d->mtime_s * 1000 + d->mtime_ns / 1000000;
        clock_gettime( CLOCK_REALTIME, &now );
        now_ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
        d->keep = now_ms - changed_ms >= 100;
    }
    d->bytes = sizeof(*d) + keys_cap * sizeof(*d->keys) + names_cap + idx_cap * (4 + 2 + 4) + size * 4;
    return d;
}

/* dc_mutex held: the least recently used directory other than keep */
static void evict_one( const struct dc_dir *keep )
{
    struct dc_dir **best = NULL, **link;
    unsigned int b;

    for (b = 0; b < DC_BUCKETS; b++)
        for (link = &buckets[b]; *link; link = &(*link)->next)
            if (*link != keep && (!best || (*link)->tick < (*best)->tick)) best = link;
    if (best)
    {
        unlink_dir( best );
        dc_stats.evicted++;
    }
}

static int answer( const struct dc_dir *d, const uint16_t *key, int keylen, char *real, size_t size )
{
    int idx = lookup_key( d, key, keylen );
    const char *name;
    size_t len;

    if (idx < 0) return IOS_DC_NOT_FOUND;
    name = d->names + d->name_off[idx];
    len = strlen( name );
    if (len >= size) return IOS_DC_UNCACHED;
    memcpy( real, name, len + 1 );
    return IOS_DC_FOUND;
}

int ios_dircache_find( int root_fd, const char *dir, const uint16_t *key, int keylen, char *real, size_t size )
{
    struct dc_dir *d, **link, *nd;
    struct stat st;
    ios_dc_fold_fn fold;
    size_t max_bytes;
    int ret;

    if (keylen <= 0 || keylen > DC_KEY_MAX) return IOS_DC_UNCACHED;
    if (fstatat( root_fd, dir, &st, 0 ) || !S_ISDIR( st.st_mode )) return IOS_DC_UNCACHED;

    pthread_mutex_lock( &dc_mutex );
    if (!(fold = dc_fold))
    {
        pthread_mutex_unlock( &dc_mutex );
        return IOS_DC_UNCACHED;
    }
    dc_stats.lookups++;
    if ((d = find_dir( st.st_dev, st.st_ino, &link )))
    {
        if (same_times( d, &st ))
        {
            d->tick = ++dc_tick;
            dc_stats.hits++;
            ret = answer( d, key, keylen, real, size );
            pthread_mutex_unlock( &dc_mutex );
            return ret;
        }
        unlink_dir( link );   /* changed since it was read */
    }
    max_bytes = dc_max_bytes;
    pthread_mutex_unlock( &dc_mutex );

    if (!(nd = read_dir( root_fd, dir, fold, max_bytes ))) return IOS_DC_UNCACHED;
    if (nd->dev != (uint64_t)st.st_dev || nd->ino != (uint64_t)st.st_ino)
    {
        free_dir( nd );   /* replaced by another directory meanwhile */
        return IOS_DC_UNCACHED;
    }

    pthread_mutex_lock( &dc_mutex );
    dc_stats.reads++;
    if ((d = find_dir( nd->dev, nd->ino, &link ))) unlink_dir( link );   /* another thread's read */
    if (!nd->keep)
    {
        ret = answer( nd, key, keylen, real, size );   /* this once, from the read */
        pthread_mutex_unlock( &dc_mutex );
        free_dir( nd );
        return ret;
    }
    nd->tick = ++dc_tick;
    nd->next = buckets[bucket_of( nd->dev, nd->ino )];
    buckets[bucket_of( nd->dev, nd->ino )] = nd;
    dc_stats.dirs++;
    dc_stats.bytes += nd->bytes;
    while ((dc_stats.dirs > dc_max_dirs || dc_stats.bytes > dc_max_bytes) && dc_stats.dirs > 1) evict_one( nd );
    ret = answer( nd, key, keylen, real, size );
    pthread_mutex_unlock( &dc_mutex );
    return ret;
}

void ios_dircache_forget_dir( int root_fd, const char *dir )
{
    struct dc_dir **link;
    struct stat st;

    if (fstatat( root_fd, dir, &st, 0 )) return;
    pthread_mutex_lock( &dc_mutex );
    if (find_dir( st.st_dev, st.st_ino, &link )) unlink_dir( link );
    pthread_mutex_unlock( &dc_mutex );
}

void ios_dircache_forget_parent( const char *path )
{
    char parent[4096];
    const char *slash;
    size_t len;

    if (!path || !*path) return;
    len = strlen( path );
    while (len > 1 && path[len - 1] == '/') len--;   /* "dir/" names dir */
    for (slash = path + len; slash > path && slash[-1] != '/'; slash--) ;
    if (slash == path) strcpy( parent, "." );
    else
    {
        len = slash - path;
        while (len > 1 && path[len - 1] == '/') len--;
        if (len >= sizeof(parent)) return;
        memcpy( parent, path, len );
        parent[len] = 0;
    }
    ios_dircache_forget_dir( AT_FDCWD, parent );
}

void ios_dircache_get_stats( struct ios_dircache_stats *s )
{
    pthread_mutex_lock( &dc_mutex );
    *s = dc_stats;
    pthread_mutex_unlock( &dc_mutex );
}

void ios_dircache_reset( void )
{
    struct dc_dir *d, *next;
    unsigned int b;

    pthread_mutex_lock( &dc_mutex );
    for (b = 0; b < DC_BUCKETS; b++)
    {
        for (d = buckets[b]; d; d = next)
        {
            next = d->next;
            free_dir( d );
        }
        buckets[b] = NULL;
    }
    memset( &dc_stats, 0, sizeof(dc_stats) );
    pthread_mutex_unlock( &dc_mutex );
}
