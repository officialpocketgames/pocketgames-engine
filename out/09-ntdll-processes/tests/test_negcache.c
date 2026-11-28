// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 09 item 13: host tests of ios_negcache.c, and the cost of a miss on the host with the
// system calls file.c's lookup makes (a full-path stat, one per folder, the last name's stat,
// the case check and item 12's directory cache, twice for the reparse retry) against the cache.

#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

#include "ios_negcache.h"
#include "ios_dircache.h"

static int checks, failures;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    fprintf( stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond ); } } while (0)

#define NAME_NOT_FOUND 0xc0000034u
#define PATH_NOT_FOUND 0xc000003au

static char root[64];
static int slow_lookups;   /* how often the "system calls" ran */

/* the NT path's key: its units upper-cased (ASCII is enough here) */
static int key_of( const char *nt, uint16_t *key )
{
    int i;

    for (i = 0; nt[i]; i++) key[i] = (nt[i] >= 'a' && nt[i] <= 'z') ? nt[i] - 32 : (unsigned char)nt[i];
    return i;
}

/* "\??\C:\rel\path" to a host path under root */
static void host_path( const char *nt, char *out, size_t size )
{
    char *p;

    snprintf( out, size, "%s/%s", root, nt + 7 );
    for (p = out; *p; p++) if (*p == '\\') *p = '/';
}

/* a query the way file.c's NtQueryAttributesFile does it: the cache first, then the lookup */
static unsigned int query( const char *nt, uint64_t now_ms )
{
    uint16_t key[512];
    int len = key_of( nt, key );
    unsigned int status;
    char path[512];
    struct stat st;

    if (ios_negcache_find( 1, key, len, now_ms, &status )) return status;
    slow_lookups++;
    host_path( nt, path, sizeof(path) );
    if (!stat( path, &st )) return 0;
    status = NAME_NOT_FOUND;
    ios_negcache_add( 1, key, len, status, now_ms );
    return status;
}

/* ntdll's own create: the file, then the path forgotten */
static void own_create( const char *nt )
{
    uint16_t key[512];
    char path[512];
    int fd;

    host_path( nt, path, sizeof(path) );
    if ((fd = open( path, O_WRONLY | O_CREAT, 0644 )) >= 0) close( fd );
    ios_negcache_forget_prefix( key, key_of( nt, key ));
}

static double now_us(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
}

static int fold( const char *name, uint16_t *out, int max )
{
    int i;

    for (i = 0; name[i] && i < max; i++) out[i] = (name[i] >= 'a' && name[i] <= 'z') ? name[i] - 32 : (unsigned char)name[i];
    return i;
}

int main(void)
{
    struct ios_negcache_stats st;
    uint16_t key[512], key2[512];
    char path[512];
    unsigned int status, i;
    int n, fd;

    snprintf( root, sizeof(root), "/tmp/test_negcache.XXXXXX" );
    if (!mkdtemp( root )) { perror( "mkdtemp" ); return 1; }
    snprintf( path, sizeof(path), "%s/Game", root );
    mkdir( path, 0755 );
    ios_negcache_config( 16384, 2000 );

    /* a repeated miss makes no system call */
    CHECK( query( "\\??\\C:\\Game\\Quests.ini", 1000 ) == NAME_NOT_FOUND );
    CHECK( slow_lookups == 1 );
    for (i = 0; i < 100; i++) CHECK( query( "\\??\\c:\\game\\QUESTS.INI", 1000 + i ) == NAME_NOT_FOUND );
    CHECK( slow_lookups == 1 );   /* the same path in another case is the same entry */
    /* the flags are part of the key (opening a reparse point itself) */
    n = key_of( "\\??\\C:\\GAME\\QUESTS.INI", key );
    CHECK( !ios_negcache_find( 0, key, n, 1200, &status ) );

    /* ntdll's own create clears it at once */
    own_create( "\\??\\C:\\Game\\Quests.ini" );
    CHECK( query( "\\??\\C:\\Game\\Quests.ini", 1300 ) == 0 );
    CHECK( slow_lookups == 2 );

    /* a folder that appears brings what's under it; a neighbour isn't touched */
    CHECK( query( "\\??\\C:\\Game\\Data\\a.pak", 1400 ) == NAME_NOT_FOUND );
    CHECK( query( "\\??\\C:\\Game\\DataX", 1400 ) == NAME_NOT_FOUND );
    CHECK( query( "\\??\\C:\\Game\\Data", 1400 ) == NAME_NOT_FOUND );
    snprintf( path, sizeof(path), "%s/Game/Data", root );
    mkdir( path, 0755 );
    snprintf( path, sizeof(path), "%s/Game/Data/a.pak", root );
    if ((fd = open( path, O_WRONLY | O_CREAT, 0644 )) >= 0) close( fd );
    ios_negcache_forget_prefix( key2, key_of( "\\??\\C:\\GAME\\DATA", key2 ));
    n = slow_lookups;
    CHECK( query( "\\??\\C:\\Game\\Data\\a.pak", 1500 ) == 0 );
    CHECK( query( "\\??\\C:\\Game\\Data", 1500 ) == 0 );
    CHECK( query( "\\??\\C:\\Game\\DataX", 1500 ) == NAME_NOT_FOUND );
    CHECK( slow_lookups == n + 2 );   /* DataX still from the cache */

    /* a path another program creates (nobody forgets it) is found after the 2 s */
    CHECK( query( "\\??\\C:\\Game\\later.ini", 2000 ) == NAME_NOT_FOUND );
    snprintf( path, sizeof(path), "%s/Game/later.ini", root );
    if ((fd = open( path, O_WRONLY | O_CREAT, 0644 )) >= 0) close( fd );
    CHECK( query( "\\??\\C:\\Game\\later.ini", 3999 ) == NAME_NOT_FOUND );   /* still within 2 s */
    CHECK( query( "\\??\\C:\\Game\\later.ini", 4000 ) == 0 );                /* expired: looked up */
    ios_negcache_get_stats( &st );
    CHECK( st.expired == 1 );

    /* the 2 s expiry exactly, and the status kept */
    n = key_of( "\\??\\C:\\NOPE\\X", key );
    ios_negcache_add( 0, key, n, PATH_NOT_FOUND, 10000 );
    CHECK( ios_negcache_find( 0, key, n, 11999, &status ) && status == PATH_NOT_FOUND );
    CHECK( !ios_negcache_find( 0, key, n, 12000, &status ) );

    /* the bound, least recently used out */
    ios_negcache_reset();
    ios_negcache_config( 4, 2000 );
    for (i = 0; i < 4; i++)
    {
        char nt[64];
        snprintf( nt, sizeof(nt), "\\??\\C:\\P%u", i );
        n = key_of( nt, key );
        ios_negcache_add( 0, key, n, NAME_NOT_FOUND, 100 );
    }
    n = key_of( "\\??\\C:\\P0", key );
    CHECK( ios_negcache_find( 0, key, n, 101, &status ) );       /* P0 used: P1 is the oldest */
    n = key_of( "\\??\\C:\\P4", key );
    ios_negcache_add( 0, key, n, NAME_NOT_FOUND, 102 );
    ios_negcache_get_stats( &st );
    CHECK( st.entries == 4 && st.evicted == 1 );
    n = key_of( "\\??\\C:\\P1", key );
    CHECK( !ios_negcache_find( 0, key, n, 103, &status ) );
    n = key_of( "\\??\\C:\\P0", key );
    CHECK( ios_negcache_find( 0, key, n, 103, &status ) );
    ios_negcache_forget_all();
    ios_negcache_get_stats( &st );
    CHECK( st.entries == 0 );

    /* the cost of a miss on the host: the lookup's system calls, then the cache */
    {
        char dir[512], full[640], comp[640];
        const char *parts[4] = { "Game Library", "Lantern Deep", "Builds", "Release" };
        uint16_t q[64];
        int qn, k, iters = 5000;
        double t0, before, after;
        struct stat sb;
        struct statfs sf;
        char real[300];

        ios_negcache_reset();
        ios_negcache_config( 16384, 2000 );
        ios_dircache_config( fold, 4096, 64u << 20 );
        snprintf( dir, sizeof(dir), "%s/drive_c", root );
        mkdir( dir, 0755 );
        snprintf( comp, sizeof(comp), "%s/c:", root );
        if (symlink( dir, comp )) perror( "symlink" );   /* like dosdevices/c: */
        for (k = 0; k < 4; k++)
        {
            size_t l = strlen( dir );
            snprintf( dir + l, sizeof(dir) - l, "/%s", parts[k] );
            mkdir( dir, 0755 );
        }
        for (k = 0; k < 600; k++)
        {
            snprintf( full, sizeof(full), "%s/file%03d.dat", dir, k );
            if ((fd = open( full, O_WRONLY | O_CREAT, 0644 )) >= 0) close( fd );
        }
        snprintf( full, sizeof(full), "%s/c:/Game Library/Lantern Deep/Builds/Release", root );
        qn = fold( "QUESTS.INI", q, 64 );
        usleep( 150000 );
        ios_dircache_find( AT_FDCWD, full, q, qn, real, sizeof(real) );   /* fill it, as item 12 does */

        t0 = now_us();
        for (i = 0; i < (unsigned int)iters; i++)
        {
            char p[700];

            snprintf( p, sizeof(p), "%s/Quests.ini", full );
            stat( p, &sb );                                   /* the full-path shortcut */
            snprintf( p, sizeof(p), "%s/c:", root );
            for (k = 0; k < 4; k++)                           /* one per folder */
            {
                size_t l = strlen( p );
                snprintf( p + l, sizeof(p) - l, "/%s", parts[k] );
                stat( p, &sb );
            }
            for (k = 0; k < 2; k++)                           /* the name, then the reparse retry */
            {
                char last[720];
                snprintf( last, sizeof(last), "%s/Quests.ini%s", p, k ? "?" : "" );
                stat( last, &sb );
                statfs( p, &sf );                             /* the case check */
                ios_dircache_find( AT_FDCWD, p, q, qn, real, sizeof(real) );
            }
        }
        before = (now_us() - t0) / iters;

        n = key_of( "\\??\\C:\\GAME LIBRARY\\LANTERN DEEP\\BUILDS\\RELEASE\\QUESTS.INI", key );
        ios_negcache_add( 1, key, n, NAME_NOT_FOUND, 1 );
        t0 = now_us();
        for (i = 0; i < (unsigned int)iters; i++) ios_negcache_find( 1, key, n, 2, &status );
        after = (now_us() - t0) / iters;
        printf( "a miss on the host: %.2f us with the lookup's system calls (item 12), %.3f us from the "
                "missing-path cache\n", before, after );
        CHECK( after < before );
    }

    {
        char cmd[128];
        snprintf( cmd, sizeof(cmd), "rm -rf '%s'", root );
        if (system( cmd )) fprintf( stderr, "couldn't remove %s\n", root );
    }
    printf( "%d checks, %d failed\n", checks, failures );
    return failures != 0;
}
