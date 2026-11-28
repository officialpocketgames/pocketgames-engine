// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 09 item 13: the negative full-path cache (see ios_negcache.h). A hash table of chained
// entries with a doubly linked use order; everything under one mutex held only for the table.

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "ios_negcache.h"

#define NC_BUCKETS 8192   /* power of two */

struct nc_entry
{
    struct nc_entry *next;          /* bucket chain */
    struct nc_entry *older, *newer; /* use order */
    uint32_t         hash;
    unsigned int     flags;
    unsigned int     status;
    uint64_t         time_ms;
    int              len;
    uint16_t         key[1];
};

static pthread_mutex_t nc_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct nc_entry *nc_buckets[NC_BUCKETS];
static struct nc_entry *nc_oldest, *nc_newest;
static unsigned int nc_max = 16384, nc_ttl = 2000;
static struct ios_negcache_stats nc_stats;

void ios_negcache_config( unsigned int max_entries, unsigned int ttl_ms )
{
    pthread_mutex_lock( &nc_mutex );
    nc_max = max_entries ? max_entries : 16384;
    nc_ttl = ttl_ms ? ttl_ms : 2000;
    pthread_mutex_unlock( &nc_mutex );
}

static uint32_t nc_hash( unsigned int flags, const uint16_t *key, int len )
{
    uint32_t h = 2166136261u ^ flags;
    int i;

    for (i = 0; i < len; i++) h = (h ^ key[i]) * 16777619u;
    return h;
}

/* nc_mutex held */
static void use_unlink( struct nc_entry *e )
{
    if (e->older) e->older->newer = e->newer;
    else nc_oldest = e->newer;
    if (e->newer) e->newer->older = e->older;
    else nc_newest = e->older;
    e->older = e->newer = NULL;
}

static void use_push( struct nc_entry *e )
{
    e->older = nc_newest;
    e->newer = NULL;
    if (nc_newest) nc_newest->newer = e;
    else nc_oldest = e;
    nc_newest = e;
}

/* nc_mutex held: the entry out of its chain and the use order, freed */
static void remove_entry( struct nc_entry *e )
{
    struct nc_entry **link = &nc_buckets[e->hash & (NC_BUCKETS - 1)];

    while (*link && *link != e) link = &(*link)->next;
    if (*link) *link = e->next;
    use_unlink( e );
    nc_stats.entries--;
    free( e );
}

static struct nc_entry *find_entry( unsigned int flags, const uint16_t *key, int len, uint32_t hash )
{
    struct nc_entry *e;

    for (e = nc_buckets[hash & (NC_BUCKETS - 1)]; e; e = e->next)
        if (e->hash == hash && e->flags == flags && e->len == len && !memcmp( e->key, key, len * sizeof(*key) ))
            return e;
    return NULL;
}

int ios_negcache_find( unsigned int flags, const uint16_t *key, int len, uint64_t now_ms, unsigned int *status )
{
    uint32_t hash;
    struct nc_entry *e;
    int ret = 0;

    if (len <= 0 || len > IOS_NEGCACHE_MAX_KEY) return 0;
    hash = nc_hash( flags, key, len );
    pthread_mutex_lock( &nc_mutex );
    nc_stats.lookups++;
    if ((e = find_entry( flags, key, len, hash )))
    {
        if (now_ms - e->time_ms < nc_ttl)
        {
            *status = e->status;
            use_unlink( e );
            use_push( e );
            nc_stats.hits++;
            ret = 1;
        }
        else
        {
            remove_entry( e );
            nc_stats.expired++;
        }
    }
    pthread_mutex_unlock( &nc_mutex );
    return ret;
}

void ios_negcache_add( unsigned int flags, const uint16_t *key, int len, unsigned int status, uint64_t now_ms )
{
    uint32_t hash;
    struct nc_entry *e;

    if (len <= 0 || len > IOS_NEGCACHE_MAX_KEY) return;
    hash = nc_hash( flags, key, len );
    pthread_mutex_lock( &nc_mutex );
    if ((e = find_entry( flags, key, len, hash )))
    {
        e->status = status;
        e->time_ms = now_ms;
        use_unlink( e );
        use_push( e );
    }
    else if ((e = malloc( sizeof(*e) + len * sizeof(*key) )))
    {
        e->hash = hash;
        e->flags = flags;
        e->status = status;
        e->time_ms = now_ms;
        e->len = len;
        memcpy( e->key, key, len * sizeof(*key) );
        e->next = nc_buckets[hash & (NC_BUCKETS - 1)];
        nc_buckets[hash & (NC_BUCKETS - 1)] = e;
        use_push( e );
        nc_stats.entries++;
        while (nc_stats.entries > nc_max && nc_oldest && nc_oldest != e)
        {
            remove_entry( nc_oldest );
            nc_stats.evicted++;
        }
    }
    pthread_mutex_unlock( &nc_mutex );
}

void ios_negcache_forget_prefix( const uint16_t *key, int len )
{
    struct nc_entry *e, *older;

    if (len <= 0) return;
    pthread_mutex_lock( &nc_mutex );
    for (e = nc_newest; e; e = older)
    {
        older = e->older;
        if (e->len < len || memcmp( e->key, key, len * sizeof(*key) )) continue;
        if (e->len > len && e->key[len] != '\\') continue;   /* "a\b" isn't under "a\" + "bc" */
        remove_entry( e );
        nc_stats.forgotten++;
    }
    pthread_mutex_unlock( &nc_mutex );
}

void ios_negcache_forget_all( void )
{
    pthread_mutex_lock( &nc_mutex );
    while (nc_oldest)
    {
        remove_entry( nc_oldest );
        nc_stats.forgotten++;
    }
    pthread_mutex_unlock( &nc_mutex );
}

void ios_negcache_get_stats( struct ios_negcache_stats *s )
{
    pthread_mutex_lock( &nc_mutex );
    *s = nc_stats;
    pthread_mutex_unlock( &nc_mutex );
}

void ios_negcache_reset( void )
{
    pthread_mutex_lock( &nc_mutex );
    while (nc_oldest) remove_entry( nc_oldest );
    memset( &nc_stats, 0, sizeof(nc_stats) );
    pthread_mutex_unlock( &nc_mutex );
}
