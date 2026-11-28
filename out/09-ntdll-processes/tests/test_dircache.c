// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 09 round 8 item 12: host tests of ios_dircache.c on real directories, against a reference
// scan written like file.c's find_file_in_dir (every entry, converted and compared case-folded,
// the first match in read order), and the cost of a miss with each.

#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ios_dircache.h"

static int checks, failures;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    fprintf( stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond ); } } while (0)

/* ---------- a fold like ntdll's: UTF-8 to UTF-16, then one upper case per unit ---------- */

static uint16_t upper( uint16_t c )
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return c - 32;     /* Latin-1: é -> É */
    if (c >= 0x3b1 && c <= 0x3c9 && c != 0x3c2) return c - 32;   /* Greek: σ -> Σ */
    return c;                                                    /* ς and ß stay, as in Wine's table */
}

static int to_utf16( const char *s, uint16_t *out, int max )
{
    const unsigned char *p = (const unsigned char *)s;
    int n = 0;

    while (*p && n < max)
    {
        unsigned int c;

        if (*p < 0x80) c = *p++;
        else if ((*p & 0xe0) == 0xc0 && p[1]) { c = ((p[0] & 0x1f) << 6) | (p[1] & 0x3f); p += 2; }
        else if ((*p & 0xf0) == 0xe0 && p[1] && p[2])
        {
            c = ((p[0] & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
            p += 3;
        }
        else { c = 0xfffd; p++; }
        out[n++] = (uint16_t)c;
    }
    return n;
}

static int fold( const char *name, uint16_t *out, int max )
{
    int i, n = to_utf16( name, out, max );

    for (i = 0; i < n; i++) out[i] = upper( out[i] );
    return n;
}

/* today's scan: every entry, the first whose folded name equals the folded query */
static int reference_scan( const char *dir, const char *query, char *real, size_t size )
{
    uint16_t q[260], e[260];
    int ql = fold( query, q, 260 ), el;
    struct dirent *de;
    DIR *d = opendir( dir );

    if (!d) return -1;
    while ((de = readdir( d )))
    {
        el = fold( de->d_name, e, 260 );
        if (el == ql && !memcmp( e, q, ql * 2 ))
        {
            snprintf( real, size, "%s", de->d_name );
            closedir( d );
            return 1;
        }
    }
    closedir( d );
    return 0;
}

static int cached( const char *dir, const char *query, char *real, size_t size )
{
    uint16_t q[260];
    int ql = fold( query, q, 260 );

    return ios_dircache_find( AT_FDCWD, dir, q, ql, real, size );
}

static uint64_t reads(void)
{
    struct ios_dircache_stats s;

    ios_dircache_get_stats( &s );
    return s.reads;
}

static void settle(void)
{
    usleep( 150000 );   /* past the 100 ms in which a changed directory isn't kept */
}

static void touch( const char *dir, const char *name )
{
    char path[4200];
    int fd;

    snprintf( path, sizeof(path), "%s/%s", dir, name );
    if ((fd = open( path, O_WRONLY | O_CREAT, 0644 )) >= 0) close( fd );
}

static double now_us(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
}

int main(void)
{
    char base[] = "/tmp/test_dircache.XXXXXX", dir[600], path[2048], real[300], ref[300];
    const char *queries[] = { "config.ini", "CONFIG.INI", "\xc3\xa9t\xc3\xa9.txt", "\xc3\x89T\xc3\x89.TXT",
                              "\xcf\x83.dat", "\xce\xa3.DAT", "\xcf\x82.dat", "stra\xc3\x9f\x65.txt",
                              "STRASSE.TXT", "missing.ini", "file599.dat", "FILE000.DAT", "Dup.txt" };
    struct ios_dircache_stats st;
    uint64_t r;
    unsigned int i;
    int ret;

    if (!mkdtemp( base )) { perror( "mkdtemp" ); return 1; }
    snprintf( dir, sizeof(dir), "%s/Release", base );
    mkdir( dir, 0755 );
    for (i = 0; i < 600; i++)
    {
        char name[32];
        snprintf( name, sizeof(name), "file%03u.dat", i );
        touch( dir, name );
    }
    touch( dir, "Config.Ini" );
    touch( dir, "\xc3\xa9t\xc3\xa9.txt" );     /* été.txt */
    touch( dir, "\xcf\x83.dat" );              /* σ.dat */
    touch( dir, "stra\xc3\x9f\x65.txt" );      /* straße.txt */
    touch( dir, "dup.txt" );                   /* two names folding alike: the first read wins */
    touch( dir, "DUP.TXT" );
    ios_dircache_config( fold, 4096, 64u << 20 );
    settle();

    /* the same answers as today's scan, non-ASCII names included */
    for (i = 0; i < sizeof(queries) / sizeof(queries[0]); i++)
    {
        int want = reference_scan( dir, queries[i], ref, sizeof(ref) );

        ret = cached( dir, queries[i], real, sizeof(real) );
        CHECK( ret == want );
        if (ret == want && want == 1) CHECK( !strcmp( real, ref ) );
    }
    CHECK( reads() == 1 );   /* one read answered them all */

    /* a miss in a cached, unchanged directory doesn't read it */
    r = reads();
    CHECK( cached( dir, "Quests.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND );
    CHECK( cached( dir, "Quests.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND );
    CHECK( reads() == r );

    /* another process creates the file: the directory's times change, it is found */
    touch( dir, "quests.INI" );
    CHECK( cached( dir, "Quests.ini", real, sizeof(real) ) == IOS_DC_FOUND && !strcmp( real, "quests.INI" ) );
    CHECK( reads() == r + 1 );
    settle();

    /* ntdll's own create, rename and delete forget the directory at once */
    CHECK( cached( dir, "new.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND );   /* kept now */
    r = reads();
    CHECK( cached( dir, "new.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND && reads() == r );
    ios_dircache_forget_dir( AT_FDCWD, dir );   /* forgotten even when nothing changed */
    CHECK( cached( dir, "new.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND && reads() == r + 1 );
    touch( dir, "New.ini" );
    snprintf( path, sizeof(path), "%s/New.ini", dir );
    ios_dircache_forget_parent( path );
    CHECK( cached( dir, "new.ini", real, sizeof(real) ) == IOS_DC_FOUND && !strcmp( real, "New.ini" ) );
    {
        char to[2048];

        snprintf( to, sizeof(to), "%s/Renamed.ini", dir );
        CHECK( !rename( path, to ) );
        ios_dircache_forget_parent( to );
        CHECK( cached( dir, "new.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND );
        CHECK( cached( dir, "RENAMED.INI", real, sizeof(real) ) == IOS_DC_FOUND && !strcmp( real, "Renamed.ini" ) );
        CHECK( !unlink( to ) );
        ios_dircache_forget_parent( to );
        CHECK( cached( dir, "renamed.ini", real, sizeof(real) ) == IOS_DC_NOT_FOUND );
    }
    CHECK( cached( base, "release", real, sizeof(real) ) == IOS_DC_FOUND && !strcmp( real, "Release" ) );
    CHECK( cached( "/nonexistent-dir-of-the-test", "a", real, sizeof(real) ) == IOS_DC_UNCACHED );

    /* the bounds: 3 folders, least recently used out */
    ios_dircache_reset();
    ios_dircache_config( fold, 3, 64u << 20 );
    for (i = 0; i < 5; i++)
    {
        snprintf( path, sizeof(path), "%s/d%u", base, i );
        mkdir( path, 0755 );
        touch( path, "x" );
    }
    settle();
    for (i = 0; i < 3; i++)
    {
        snprintf( path, sizeof(path), "%s/d%u", base, i );
        cached( path, "x", real, sizeof(real) );
    }
    snprintf( path, sizeof(path), "%s/d0", base );
    cached( path, "x", real, sizeof(real) );            /* d0 used last: d1 is the oldest */
    snprintf( path, sizeof(path), "%s/d3", base );
    cached( path, "x", real, sizeof(real) );            /* d1 goes */
    ios_dircache_get_stats( &st );
    CHECK( st.dirs == 3 && st.evicted == 1 );
    r = reads();
    snprintf( path, sizeof(path), "%s/d0", base );
    cached( path, "x", real, sizeof(real) );
    CHECK( reads() == r );                              /* d0 still cached */
    snprintf( path, sizeof(path), "%s/d1", base );
    cached( path, "x", real, sizeof(real) );
    CHECK( reads() == r + 1 );                          /* d1 read again */
    /* a folder needing more than an eighth of the byte bound isn't cached */
    ios_dircache_reset();
    ios_dircache_config( fold, 4096, 64 * 1024 );
    CHECK( cached( dir, "config.ini", real, sizeof(real) ) == IOS_DC_UNCACHED );
    ios_dircache_get_stats( &st );
    CHECK( st.dirs == 0 );

    /* the cost of a miss in a 600-entry folder: today's scan, and the cache */
    ios_dircache_reset();
    ios_dircache_config( fold, 4096, 64u << 20 );
    cached( dir, "fill.ini", real, sizeof(real) );
    {
        const int n = 2000;
        double t0, scan_us, cache_us;

        t0 = now_us();
        for (i = 0; i < (unsigned int)n; i++) reference_scan( dir, "Quests.ini", ref, sizeof(ref) );
        scan_us = (now_us() - t0) / n;
        t0 = now_us();
        for (i = 0; i < (unsigned int)n; i++) cached( dir, "Quests.ini", real, sizeof(real) );
        cache_us = (now_us() - t0) / n;
        printf( "a miss in a folder of %d entries: scan %.1f us, cache %.2f us\n", 600 + 8, scan_us, cache_us );
        CHECK( cache_us < scan_us );
    }

    /* clean up */
    {
        char cmd[2048];
        snprintf( cmd, sizeof(cmd), "rm -rf '%s'", base );
        if (system( cmd )) fprintf( stderr, "couldn't remove %s\n", base );
    }
    printf( "%d checks, %d failed\n", checks, failures );
    return failures != 0;
}
