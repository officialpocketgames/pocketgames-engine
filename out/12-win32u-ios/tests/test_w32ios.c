// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Host tests of the pure parts of the iOS win32u (spec 12 Part G). Build and run with
// run-host-tests.sh (any C11 compiler; no Wine, no iOS SDK needed).

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "w32ios_pure.h"
#include "w32ios_kmt_pure.h"

typedef void *HWND;
typedef void *HCURSOR;
typedef unsigned int UINT;
typedef int INT;
typedef uint32_t DWORD;
typedef int BOOL;
typedef struct { int32_t left, top, right, bottom; } RECT;
struct window_rects;
struct window_surface;
#include "wine_unix_contract.h"

static int failures, checks;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf( "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond ); } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf( "%s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b ); } } while (0)

static int same( struct w32ios_size s, int w, int h ) { return s.w == w && s.h == h; }

/* ---------------------------------------------------------------- Part C: modes */

static void test_modes( void )
{
    struct w32ios_size def = { 1024, 768 }, list[W32IOS_STD_MODE_COUNT + 1];
    static const int expect_default[][2] =
    {
        { 1024, 768 }, { 640, 360 }, { 640, 400 }, { 640, 480 }, { 720, 480 }, { 720, 576 },
        { 800, 480 }, { 800, 600 }, { 848, 480 }, { 854, 480 }, { 960, 540 }, { 960, 600 },
        { 960, 720 }, { 1024, 576 }, { 1024, 600 }, { 1024, 640 }, { 1152, 648 }, { 1176, 664 },
    };
    int i, j, count;

    /* order, cap, current first */
    count = w32ios_build_modes( def, def, 0, list, W32IOS_STD_MODE_COUNT + 1 );
    CHECK_EQ( count, 18 );
    for (i = 0; i < count && i < 18; i++) CHECK( same( list[i], expect_default[i][0], expect_default[i][1] ) );

    /* a smaller current mode: first, then the same standard list (the list doesn't shrink) */
    {
        struct w32ios_size cur = { 640, 480 };
        count = w32ios_build_modes( cur, def, 0, list, W32IOS_STD_MODE_COUNT + 1 );
        CHECK_EQ( count, 18 );
        CHECK( same( list[0], 640, 480 ) );
        CHECK( same( list[1], 640, 360 ) );
        CHECK( same( list[2], 640, 400 ) );
        CHECK( same( list[3], 720, 480 ) );   /* 640x480 not twice */
        CHECK( same( list[15], 1024, 768 ) );
    }

    /* a current mode above the default (1280x720 through the four-times rule) */
    {
        struct w32ios_size cur = { 1280, 720 };
        count = w32ios_build_modes( cur, def, 0, list, W32IOS_STD_MODE_COUNT + 1 );
        CHECK_EQ( count, 19 );
        CHECK( same( list[0], 1280, 720 ) );
        CHECK( same( list[16], 1024, 768 ) );
    }

    /* PG_EXTENDED_MODES=1: four times the default's pixels (2048x1536 is exactly that) */
    count = w32ios_build_modes( def, def, 1, list, W32IOS_STD_MODE_COUNT + 1 );
    CHECK_EQ( count, 36 );
    CHECK( same( list[count - 1], 2048, 1536 ) );

    /* no duplicates, ever */
    for (i = 0; i < count; i++)
        for (j = i + 1; j < count; j++) CHECK( !same( list[i], list[j].w, list[j].h ) );

    /* max respected */
    CHECK_EQ( w32ios_build_modes( def, def, 0, list, 3 ), 3 );
    CHECK_EQ( w32ios_build_modes( def, def, 0, list, 0 ), 0 );

    /* the standard table itself */
    CHECK( same( w32ios_std_modes[0], 640, 360 ) );
    CHECK( same( w32ios_std_modes[W32IOS_STD_MODE_COUNT - 1], 2560, 1440 ) );
}

static void test_mode_decision( void )
{
    struct w32ios_size def = { 1024, 768 }, cur = { 1024, 768 }, out;

    /* restore */
    CHECK_EQ( w32ios_mode_decision( 0, 0, 0, 0, 0, cur, def, 0, &out ), W32IOS_CDS_RESTORE );
    CHECK( same( out, 1024, 768 ) );
    {
        struct w32ios_size cur2 = { 800, 600 };
        CHECK_EQ( w32ios_mode_decision( 1, 0, 0, 0, 0, cur2, def, 0, &out ), W32IOS_CDS_RESTORE );
        CHECK( same( out, 1024, 768 ) );
    }
    /* in the list */
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 800, 600, cur, def, 0, &out ), W32IOS_CDS_ACCEPT );
    CHECK( same( out, 800, 600 ) );
    /* the four-times rule: standard modes up to four times the default's pixels */
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 1280, 720, cur, def, 0, &out ), W32IOS_CDS_ACCEPT );
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 1920, 1080, cur, def, 0, &out ), W32IOS_CDS_ACCEPT );
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 2048, 1536, cur, def, 0, &out ), W32IOS_CDS_ACCEPT );
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 2560, 1440, cur, def, 0, &out ), W32IOS_CDS_BADMODE );
    /* not a standard mode */
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 1000, 700, cur, def, 0, &out ), W32IOS_CDS_BADMODE );
    CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 0, 0, cur, def, 0, &out ), W32IOS_CDS_BADMODE );
    /* the session default even when it isn't standard */
    {
        struct w32ios_size odd = { 1000, 700 };
        CHECK_EQ( w32ios_mode_decision( 1, 1, 1, 1000, 700, cur, odd, 0, &out ), W32IOS_CDS_ACCEPT );
    }
    /* one field: the other keeps the current value */
    CHECK_EQ( w32ios_mode_decision( 1, 1, 0, 800, 0, cur, def, 0, &out ), W32IOS_CDS_BADMODE );
    CHECK( same( out, 800, 768 ) );
    {
        struct w32ios_size cur2 = { 1024, 600 };
        CHECK_EQ( w32ios_mode_decision( 1, 0, 1, 0, 576, cur2, def, 0, &out ), W32IOS_CDS_ACCEPT );
        CHECK( same( out, 1024, 576 ) );
    }
}

static size_t wide( uint16_t *dst, const char *src )
{
    size_t i;
    for (i = 0; src[i]; i++) dst[i] = (unsigned char)src[i];
    dst[i] = 0;
    return i;
}

static void test_device_names( void )
{
    uint16_t name[64];
    size_t len;

    CHECK_EQ( w32ios_match_device( NULL, 0 ), W32IOS_DEV_ADAPTER );
    len = wide( name, "" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_ADAPTER );
    len = wide( name, "\\\\.\\DISPLAY1" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_ADAPTER );
    len = wide( name, "\\\\.\\display1" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_ADAPTER );
    CHECK_EQ( w32ios_match_device( name, len + 1 ), W32IOS_DEV_ADAPTER );   /* a counted NUL */
    len = wide( name, "\\\\.\\DISPLAY1\\Monitor0" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_MONITOR );
    len = wide( name, "\\\\.\\Display1\\MONITOR0" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_MONITOR );
    len = wide( name, "\\\\.\\DISPLAY2" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_NONE );
    len = wide( name, "\\\\.\\DISPLAY10" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_NONE );
    len = wide( name, "WinDisc" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_NONE );
    len = wide( name, "\\\\.\\DISPLAY1\\Monitor1" );
    CHECK_EQ( w32ios_match_device( name, len ), W32IOS_DEV_NONE );
}

static void test_driver_version( void )
{
    CHECK( !strcmp( w32ios_driver_version( 0x10de ), "32.0.15.8157" ) );
    CHECK( !strcmp( w32ios_driver_version( 0x1002 ), "35.0.21025.1024" ) );
    CHECK( !strcmp( w32ios_driver_version( 0x8086 ), "35.0.101.6314" ) );
    CHECK( !strcmp( w32ios_driver_version( 0x106b ), "35.0.10.1000" ) );
    CHECK_EQ( w32ios_pack_version( "32.0.15.8157" ), 0x00200000000f1fddll );
    CHECK_EQ( w32ios_pack_version( "35.0.10.1000" ), 0x00230000000a03e8ll );
    CHECK_EQ( w32ios_pack_version( "35.0.21025.1024" ), (35ll << 48) | (21025ll << 16) | 1024 );
    CHECK_EQ( w32ios_pack_version( "1.2.3.4" ), 0x0001000200030004ll );
    CHECK_EQ( w32ios_pack_version( NULL ), 0 );
}

static void test_session_default( void )
{
    struct w32ios_size s;

    s = w32ios_session_default( "1366", "1024" );
    CHECK( same( s, 1366, 1024 ) );
    s = w32ios_session_default( NULL, "768" );
    CHECK( same( s, 1024, 768 ) );
    s = w32ios_session_default( "0", "768" );
    CHECK( same( s, 1024, 768 ) );
    s = w32ios_session_default( "-5", "768" );
    CHECK( same( s, 1024, 768 ) );
    s = w32ios_session_default( "abc", "1" );
    CHECK( same( s, 1024, 768 ) );
    s = w32ios_session_default( " 800 ", "600" );
    CHECK( same( s, 800, 600 ) );

    /* clarification 6: only a process with no parent starts a session */
    CHECK( w32ios_is_session_root( 1, 0 ) );
    CHECK( !w32ios_is_session_root( 1, 0x20 ) );   /* wineboot, a launcher's game, services */
    CHECK( !w32ios_is_session_root( 0, 0 ) );      /* the query failed */
}

/* clarification 10: the display state as w32ios_display_session_start changes it */
struct launch_state { int set; struct w32ios_size def, cur; };

static enum w32ios_launch_size launch( struct launch_state *st, const char *w, const char *h, int others )
{
    struct w32ios_size want = w32ios_session_default( w, h );
    enum w32ios_launch_size what = w32ios_launch_size( !st->set, st->set ? st->cur : want, want, 0 );

    if (what == W32IOS_LAUNCH_CHANGE && others) what = W32IOS_LAUNCH_STAYS;
    switch (what)
    {
    case W32IOS_LAUNCH_FIRST:
    case W32IOS_LAUNCH_CHANGE: st->def = st->cur = want; st->set = 1; break;
    case W32IOS_LAUNCH_SAME:   st->def = want; break;
    case W32IOS_LAUNCH_STAYS:  break;
    }
    return what;
}

static void test_launch_size( void )
{
    static const struct w32ios_size s1280 = { 1280, 720 }, s960 = { 960, 720 }, s1024 = { 1024, 768 };
    struct w32ios_size modes[W32IOS_STD_MODE_COUNT + 1];
    struct launch_state st = { 0 };
    int n, i, has_1280;

    /* the decision alone */
    CHECK_EQ( w32ios_launch_size( 1, s1024, s1280, 1 ), W32IOS_LAUNCH_FIRST );
    CHECK_EQ( w32ios_launch_size( 0, s1280, s1280, 1 ), W32IOS_LAUNCH_SAME );
    CHECK_EQ( w32ios_launch_size( 0, s1280, s960, 0 ), W32IOS_LAUNCH_CHANGE );
    CHECK_EQ( w32ios_launch_size( 0, s1280, s960, 1 ), W32IOS_LAUNCH_STAYS );

    /* two top-level programs in one session: 1280x720, then 960x720 with nothing else running */
    CHECK_EQ( launch( &st, "1280", "720", 0 ), W32IOS_LAUNCH_FIRST );
    CHECK( same( st.cur, 1280, 720 ) );
    CHECK_EQ( launch( &st, "960", "720", 0 ), W32IOS_LAUNCH_CHANGE );
    CHECK( same( st.cur, 960, 720 ) && same( st.def, 960, 720 ) );
    /* what its first EnumDisplaySettings sees: current first, no mode above its own pixel count */
    n = w32ios_build_modes( st.cur, st.def, 0, modes, W32IOS_STD_MODE_COUNT + 1 );
    CHECK( n > 0 && same( modes[0], 960, 720 ) );
    for (i = 0, has_1280 = 0; i < n; i++) if (same( modes[i], 1280, 720 )) has_1280 = 1;
    CHECK( !has_1280 );

    /* refused: a third program asks for 1280x720 while another user program runs */
    CHECK_EQ( launch( &st, "1280", "720", 1 ), W32IOS_LAUNCH_STAYS );
    CHECK( same( st.cur, 960, 720 ) && same( st.def, 960, 720 ) );

    /* the same size again: nothing to change, whoever runs */
    CHECK_EQ( launch( &st, "960", "720", 1 ), W32IOS_LAUNCH_SAME );
    /* after a ChangeDisplaySettings to 800x600, a program asking for 960x720 gets it back */
    st.cur.w = 800; st.cur.h = 600;
    CHECK_EQ( launch( &st, "960", "720", 0 ), W32IOS_LAUNCH_CHANGE );
    CHECK( same( st.cur, 960, 720 ) );
}

static size_t to16( uint16_t *out, size_t cap, const char *s )
{
    size_t i;
    for (i = 0; s[i] && i < cap - 1; i++) out[i] = (uint16_t)(unsigned char)s[i];
    out[i] = 0;
    return i;
}

static int user_program( const char *path, const char *root, const char *name )
{
    uint16_t p[128], r[64], n[64];
    size_t pl = path ? to16( p, 128, path ) : 0, rl = to16( r, 64, root ), nl = to16( n, 64, name );
    return w32ios_is_user_program( path ? p : NULL, pl, r, rl, n, nl );
}

static void test_user_program( void )
{
    CHECK( !user_program( "C:\\windows\\system32\\services.exe", "C:\\windows", "services.exe" ) );
    CHECK( !user_program( "C:\\windows\\explorer.exe", "C:\\windows", "explorer.exe" ) );
    CHECK( !user_program( "c:\\WINDOWS\\SysWOW64\\winedevice.exe", "C:\\windows", "winedevice.exe" ) );
    CHECK( !user_program( "C:\\windows\\system32\\conhost.exe", "C:\\windows\\", "conhost.exe" ) );
    CHECK( user_program( "C:\\Games\\Game\\Game.exe", "C:\\windows", "Game.exe" ) );
    CHECK( user_program( "C:\\windowsapps\\Game.exe", "C:\\windows", "Game.exe" ) );   /* not inside */
    CHECK( user_program( "C:\\windows", "C:\\windows", "windows" ) );
    CHECK( user_program( NULL, "C:\\windows", "Game.exe" ) );                         /* unreadable */
    CHECK( user_program( "C:\\Games\\Game.exe", "", "Game.exe" ) );                   /* no root */
    /* helpers don't count, wherever they are */
    CHECK( !user_program( "C:\\Games\\Game\\UnityCrashHandler64.exe", "C:\\windows", "UnityCrashHandler64.exe" ) );
    CHECK( !user_program( NULL, "C:\\windows", "CrashReporter.exe" ) );
    CHECK( !user_program( "C:\\Games\\x\\BugReport.exe", "C:\\windows", "BugReport.exe" ) );
    CHECK( !user_program( "C:\\Games\\x\\EpicHelper.exe", "C:\\windows", "EpicHelper.exe" ) );
}

/* ---------------------------------------------------------------- Part E */

static void test_cursor( void )
{
    uint8_t out[4 * 4];

    /* colour with alpha: as is (a transparent pixel's colour cleared) */
    {
        const uint8_t color[] = { 10, 20, 30, 128,  1, 2, 3, 0 };
        CHECK( w32ios_cursor_has_alpha( color, 2, 1 ) );
        w32ios_cursor_color( color, NULL, 2, 1, out );
        CHECK( out[0] == 10 && out[1] == 20 && out[2] == 30 && out[3] == 128 );
        CHECK( out[4] == 0 && out[5] == 0 && out[6] == 0 && out[7] == 0 );
    }
    /* colour without alpha: alpha from the AND mask, 0 = opaque */
    {
        const uint8_t color[] = { 10, 20, 30, 0,  40, 50, 60, 0 };
        const uint8_t mask[4] = { 0x40, 0, 0, 0 };   /* pixel 1 transparent */
        CHECK( !w32ios_cursor_has_alpha( color, 2, 1 ) );
        w32ios_cursor_color( color, mask, 2, 1, out );
        CHECK( out[0] == 10 && out[1] == 20 && out[2] == 30 && out[3] == 255 );
        CHECK( out[7] == 0 );
    }
    /* two rows: the mask's rows are padded to 32 bits */
    {
        const uint8_t color[] = { 1, 1, 1, 0,  2, 2, 2, 0 };
        const uint8_t mask[8] = { 0x00, 0, 0, 0,  0x80, 0, 0, 0 };   /* row 1 transparent */
        w32ios_cursor_color( color, mask, 1, 2, out );
        CHECK( out[3] == 255 && out[7] == 0 );
    }
    /* monochrome: AND above XOR. AND-only transparent, XOR white, neither black */
    {
        const uint8_t mask[8] = { 0x90, 0, 0, 0,  0x50, 0, 0, 0 };   /* AND 1001, XOR 0101 */
        w32ios_cursor_mono( mask, 4, 1, out );
        CHECK( out[0] == 0 && out[3] == 0 );                                      /* AND only */
        CHECK( out[4] == 255 && out[5] == 255 && out[6] == 255 && out[7] == 255 ); /* XOR */
        CHECK( out[8] == 0 && out[9] == 0 && out[10] == 0 && out[11] == 255 );    /* neither */
        CHECK( out[12] == 255 && out[15] == 255 );                                 /* both: XOR */
    }
}

static void test_extended_key( void )
{
    CHECK( !w32ios_key_extended( 0x41, 0x1e, 1 ) );       /* 'A' */
    CHECK( w32ios_key_extended( 0x25, 0xe04b, 1 ) );      /* left arrow, e0 prefix */
    CHECK( w32ios_key_extended( 0x25, 0xe04b, 0 ) );      /* the prefix counts even without the nav rule */
    CHECK( w32ios_key_extended( 0x13, 0xe11d, 1 ) );      /* e1 prefix */
    CHECK( w32ios_key_extended( 0x21, 0x49, 1 ) );        /* Page Up without prefix: nav rule */
    CHECK( !w32ios_key_extended( 0x21, 0x49, 0 ) );       /* PG_NAV_KEYS_E0=0 */
    CHECK( w32ios_key_extended( 0x2e, 0x53, 1 ) );        /* Delete */
    CHECK( w32ios_key_extended( 0x2d, 0x52, 1 ) );        /* Insert */
    CHECK( w32ios_key_extended( 0x24, 0x47, 1 ) );        /* Home */
    CHECK( w32ios_key_extended( 0x28, 0x50, 1 ) );        /* Down */
    CHECK( !w32ios_key_extended( 0x0d, 0x1c, 1 ) );       /* Return */
    CHECK( !w32ios_key_extended( 0x10, 0x2a, 1 ) );       /* Shift */
}

static void test_log_event( void )
{
    CHECK( w32ios_log_event( 0 ) && w32ios_log_event( 7 ) );
    CHECK( !w32ios_log_event( 8 ) && !w32ios_log_event( 300 ) );
    CHECK( w32ios_log_event( 256 ) && w32ios_log_event( 512 ) );
}

/* spec 15 clarification 9b: the raw input diagnostics' counts and slot devices */
static void test_diag( void )
{
    struct w32ios_diag d;

    memset( &d, 0, sizeof(d) );
    CHECK_EQ( w32ios_diag_due( &d, 100000 ), 0 );        /* nothing counted */
    CHECK_EQ( w32ios_diag_event( &d, 1000 ), 1 );
    CHECK_EQ( w32ios_diag_event( &d, 2000 ), 2 );
    CHECK_EQ( w32ios_diag_event( &d, 3000 ), 3 );
    CHECK_EQ( w32ios_diag_due( &d, 5999 ), 0 );          /* the window began at 1000 */
    CHECK_EQ( w32ios_diag_due( &d, 6000 ), 3 );
    CHECK_EQ( w32ios_diag_due( &d, 12000 ), 0 );         /* no events since */
    CHECK_EQ( w32ios_diag_event( &d, 12000 ), 4 );
    CHECK_EQ( w32ios_diag_due( &d, 12000 ), 1 );         /* that window began at 6000 */
    CHECK_EQ( w32ios_diag_event( &d, 13000 ), 5 );
    CHECK_EQ( w32ios_diag_due( &d, 16999 ), 0 );         /* the next began at 12000 */
    CHECK_EQ( w32ios_diag_due( &d, 17000 ), 1 );
    CHECK_EQ( d.total, 5 );
    CHECK_EQ( w32ios_diag_due( &d, 1000 ), 0 );          /* a clock before the window */

    CHECK_EQ( w32ios_rawinput_slot( 0x101, 0x045e, 0x028e ), 0 );
    CHECK_EQ( w32ios_rawinput_slot( 0x104, 0x045e, 0x028e ), 3 );
    CHECK_EQ( w32ios_rawinput_slot( 0x100, 0x054c, 0x0ce6 ), -1 );   /* the HID pad */
    CHECK_EQ( w32ios_rawinput_slot( 0x105, 0x045e, 0x028e ), -1 );
    CHECK_EQ( w32ios_rawinput_slot( 0x102, 0x045e, 0x02ea ), -1 );   /* another Microsoft pad */
}

static void test_slicing( void )
{
    int final;

    CHECK_EQ( w32ios_slice_deadline( 1000, 0, 0, W32IOS_SLICE, &final ), 1000 + 160000 );
    CHECK_EQ( final, 0 );
    CHECK_EQ( w32ios_slice_deadline( 1000, 1, 50000, W32IOS_SLICE, &final ), 50000 );
    CHECK_EQ( final, 1 );
    CHECK_EQ( w32ios_slice_deadline( 1000, 1, 161000, W32IOS_SLICE, &final ), 161000 );
    CHECK_EQ( final, 1 );
    CHECK_EQ( w32ios_slice_deadline( 1000, 1, 200000, W32IOS_SLICE, &final ), 161000 );
    CHECK_EQ( final, 0 );
    CHECK_EQ( w32ios_slice_deadline( 1000, 1, 500, W32IOS_SLICE, &final ), 500 );   /* already past */
    CHECK_EQ( final, 1 );

    /* a pure poll's set_queue_mask request at most once a second */
    CHECK( w32ios_poll_skip_request( 1, 1500, 1000 ) );
    CHECK( !w32ios_poll_skip_request( 1, 2000, 1000 ) );
    CHECK( !w32ios_poll_skip_request( 0, 1500, 1000 ) );
    CHECK( w32ios_poll_skip_request( 1, 100, 0xffffff00u ) );   /* tick wrap */
}

static void test_rects( void )
{
    CHECK( w32ios_covers_screen( 0, 0, 1024, 768, 1024, 768 ) );
    CHECK( w32ios_covers_screen( -8, -8, 1032, 776, 1024, 768 ) );
    CHECK( !w32ios_covers_screen( 0, 0, 1023, 768, 1024, 768 ) );
    CHECK( !w32ios_dialog_candidate( 0, 0, 31, 100, 1024, 768 ) );
    CHECK( !w32ios_dialog_candidate( 0, 0, 100, 31, 1024, 768 ) );
    CHECK( w32ios_dialog_candidate( 0, 0, 32, 32, 1024, 768 ) );
    CHECK( w32ios_dialog_candidate( 100, 100, 400, 300, 1024, 768 ) );
    CHECK( !w32ios_dialog_candidate( 0, 0, 1024, 768, 1024, 768 ) );
    /* clarification 13: the game's own window marks its thread too */
    CHECK( w32ios_wait_candidate( 0, 0, 1024, 768 ) );
    CHECK( w32ios_wait_candidate( -8, -31, 1288, 728 ) );
    CHECK( w32ios_wait_candidate( 100, 100, 400, 300 ) );
    CHECK( w32ios_wait_candidate( 0, 0, 32, 32 ) );
    CHECK( !w32ios_wait_candidate( 0, 0, 31, 100 ) );
    CHECK( !w32ios_wait_candidate( 0, 0, 100, 31 ) );
    CHECK( !w32ios_wait_candidate( 0, 0, 0, 0 ) );
}

/* ---------------------------------------------------------------- Part B */

static int dead_slot = -1;
static void *slot_pebs[W32IOS_PP_SLOTS];

static int fake_is_dead( void *peb, uint32_t pid, void *ctx )
{
    return dead_slot >= 0 && peb == slot_pebs[dead_slot];
}

/* clarification 11: the B4 state of each slot, written fresh when a process takes the slot (as
 * init_proc does), and the rule B4 applies to it */
struct b4_slot { int ran_init_user, tried; };
static struct w32ios_pp_table b4_table;
static struct b4_slot b4_slots[W32IOS_PP_SLOTS];

static int b4_take( void *peb, uint32_t pid )
{
    int reuse, index = w32ios_pp_pick( &b4_table, peb, pid, NULL, NULL, &reuse );

    if (index >= 0 && !reuse)
    {
        w32ios_pp_begin( &b4_table, index );
        memset( &b4_slots[index], 0, sizeof(b4_slots[index]) );
        w32ios_pp_publish( &b4_table, index, peb, pid );
    }
    return index;
}

/* a thread of the slot's process finds no desktop window: does B4 run now? */
static int b4_miss( int index, int enabled, int initialized )
{
    struct b4_slot *slot = &b4_slots[index];

    if (!w32ios_child_desktop_due( enabled, initialized, slot->ran_init_user, slot->tried )) return 0;
    slot->tried = 1;
    return 1;
}

static void test_init_user_mark( void )
{
    char pebs[W32IOS_PP_SLOTS + 2], *P = &pebs[0];
    int a, b, c, i;

    memset( &b4_table, 0, sizeof(b4_table) );

    /* nothing before init_user has run anywhere */
    a = b4_take( P, 0x20 );
    CHECK( !b4_miss( a, 1, 0 ) );

    /* A runs init_user: its slot is marked, B4 never runs for it */
    b4_slots[a].ran_init_user = 1;
    CHECK( !b4_miss( a, 1, 1 ) );
    CHECK( !b4_miss( a, 1, 1 ) );

    /* A ends; B lands on the same PEB with id 0x140: unmarked, B4 runs once */
    b = b4_take( P, 0x140 );
    CHECK( b >= 0 && !b4_slots[b].ran_init_user );
    CHECK( b4_miss( b, 1, 1 ) );
    CHECK( !b4_miss( b, 1, 1 ) );          /* a second miss doesn't repeat it */

    /* C with another PEB behaves as B */
    c = b4_take( &pebs[1], 0x150 );
    CHECK( c >= 0 && c != a );
    CHECK( b4_miss( c, 1, 1 ) );
    CHECK( !b4_miss( c, 1, 1 ) );

    /* PG_CHILD_DESKTOP=0: nothing for an unmarked process */
    memset( &b4_slots[c], 0, sizeof(b4_slots[c]) );
    CHECK( !b4_miss( c, 0, 1 ) );

    /* a full table: the later process at A's PEB takes A's own slot, written fresh */
    memset( &b4_table, 0, sizeof(b4_table) );
    a = b4_take( P, 0x20 );
    b4_slots[a].ran_init_user = 1;
    for (i = 1; i < W32IOS_PP_SLOTS; i++) b4_take( &pebs[i + 1], 0x1000 + i );
    b = b4_take( P, 0x140 );
    CHECK_EQ( b, a );
    CHECK( !b4_slots[b].ran_init_user );   /* the mark didn't pass on */
    CHECK( b4_miss( b, 1, 1 ) );
    CHECK( !b4_miss( b, 1, 1 ) );
    CHECK( !b4_miss( b, 0, 1 ) );
}

/* clarification 14: when the bridge hears a window's top-level ancestor */
static void test_toplevel_report( void )
{
    CHECK( w32ios_toplevel_due( 1, 1, 0, 0 ) );
    CHECK( !w32ios_toplevel_due( 0, 1, 0, 0 ) );   /* the bridge doesn't define it */
    CHECK( !w32ios_toplevel_due( 1, 0, 0, 0 ) );   /* not the window's thread */
    CHECK( !w32ios_toplevel_due( 1, 1, 1, 0 ) );   /* the desktop window */
    CHECK( !w32ios_toplevel_due( 1, 1, 0, 1 ) );   /* message-only */

    CHECK( w32ios_style_changes_parenting( 0x10000000, 0x50000000 ) );   /* WS_CHILD added */
    CHECK( w32ios_style_changes_parenting( 0x50000000, 0x10000000 ) );   /* removed */
    CHECK( w32ios_style_changes_parenting( 0x00000000, 0x80000000 ) );   /* WS_POPUP */
    CHECK( !w32ios_style_changes_parenting( 0x40000000, 0x50C00000 ) );  /* visible, caption only */
    CHECK( !w32ios_style_changes_parenting( 0, 0 ) );
}

/* item 15: the desktop's foreground as w32ios_window_shown changes it; the messages are those
 * upstream's set_active_window sends for an activation */
struct fg_state { int window, pid, alive; int msgs[4], n_msgs; };

static void fg_show( struct fg_state *st, int enabled, int window, int pid, uint32_t style, uint32_t exstyle,
                     int owned, int w, int h )
{
    static const int activation[4] = { 0x0086 /* WM_NCACTIVATE */, 0x001c /* WM_ACTIVATEAPP */,
                                       0x0006 /* WM_ACTIVATE */, 0x0007 /* WM_SETFOCUS */ };
    int none = !st->window || !st->alive;

    if (!w32ios_first_show_due( enabled, w32ios_first_show_qualifies( 1, style, exstyle, owned, w, h ), none )) return;
    st->window = window;
    st->pid = pid;
    st->alive = 1;
    memcpy( st->msgs, activation, sizeof(activation) );
    st->n_msgs = 4;
}

static void test_first_show( void )
{
    const uint32_t shown = 0x10CF0000 /* WS_VISIBLE | WS_OVERLAPPEDWINDOW */, popup = 0x90000000;
    struct fg_state st = { 0 };

    /* the rule alone */
    CHECK( w32ios_first_show_qualifies( 1, shown, 0, 0, 1280, 720 ) );
    CHECK( w32ios_first_show_qualifies( 1, popup, 0, 0, 320, 200 ) );           /* a full-screen popup */
    CHECK( !w32ios_first_show_qualifies( 1, shown, 0, 0, 319, 720 ) );          /* small */
    CHECK( !w32ios_first_show_qualifies( 1, shown, 0, 0, 640, 199 ) );
    CHECK( !w32ios_first_show_qualifies( 1, shown, 0x80, 0, 1280, 720 ) );      /* tool window */
    CHECK( !w32ios_first_show_qualifies( 1, shown, 0, 1, 1280, 720 ) );         /* owned */
    CHECK( !w32ios_first_show_qualifies( 1, shown & ~0x10000000u, 0, 0, 1280, 720 ) );   /* hidden */
    CHECK( !w32ios_first_show_qualifies( 1, 0x50000000, 0, 0, 1280, 720 ) );    /* a child */
    CHECK( !w32ios_first_show_qualifies( 0, shown, 0, 0, 1280, 720 ) );         /* not top-level */
    CHECK( !w32ios_first_show_due( 0, 1, 1 ) );                                  /* PG_FOREGROUND_FIX=0 */
    CHECK( !w32ios_first_show_due( 1, 1, 0 ) );                                  /* a running foreground */
    CHECK( w32ios_first_show_due( 1, 1, 1 ) );

    /* small, tool and owned windows don't take the foreground */
    fg_show( &st, 1, 1, 0x20, shown, 0, 0, 200, 100 );
    fg_show( &st, 1, 2, 0x20, shown, 0x80, 0, 1280, 720 );
    fg_show( &st, 1, 3, 0x20, shown, 0, 1, 1280, 720 );
    CHECK( !st.window && !st.n_msgs );
    /* with PG_FOREGROUND_FIX=0 the game's window doesn't either */
    fg_show( &st, 0, 4, 0x20, shown, 0, 0, 1280, 720 );
    CHECK( !st.window );
    /* the game's shown window becomes foreground, with the activation messages */
    fg_show( &st, 1, 5, 0x20, shown, 0, 0, 1280, 720 );
    CHECK_EQ( st.window, 5 );
    CHECK_EQ( st.n_msgs, 4 );
    CHECK( st.msgs[0] == 0x86 && st.msgs[1] == 0x1c && st.msgs[2] == 0x06 && st.msgs[3] == 0x07 );
    /* a second program's window doesn't take it from the running one */
    st.n_msgs = 0;
    fg_show( &st, 1, 6, 0x24, shown, 0, 0, 1280, 720 );
    CHECK_EQ( st.window, 5 );
    CHECK_EQ( st.n_msgs, 0 );
    /* once that program has ended, it does */
    st.alive = 0;
    fg_show( &st, 1, 6, 0x24, shown, 0, 0, 1280, 720 );
    CHECK( st.window == 6 && st.pid == 0x24 );

    /* the logged reasons */
    CHECK( !strcmp( w32ios_foreground_reason_name( "first shown", 0, 1 ), "first shown" ) );
    CHECK( !strcmp( w32ios_foreground_reason_name( "controller", 0, 0 ), "controller" ) );
    CHECK( !strcmp( w32ios_foreground_reason_name( NULL, 1, 0 ), "click" ) );
    CHECK( !strcmp( w32ios_foreground_reason_name( NULL, 0, 1 ), "internal" ) );
    CHECK( !strcmp( w32ios_foreground_reason_name( NULL, 0, 0 ), "activated" ) );
}

/* item 16: user32 init of a process, as w32ios_initialize_client_procs runs it: init_user (and
 * winstation_init) for the session's first process only, then the per-process connection */
struct d16_proc { int has_desktop, connected, connects; };

static void d16_user32_init( struct d16_proc *p, int *session_init_done )
{
    if (!*session_init_done) { *session_init_done = 1; p->has_desktop = 1; }   /* init_user */
    if (w32ios_desktop_connect_due( p->has_desktop, p->connected ))
    {
        p->connected = 1;
        p->connects++;
        p->has_desktop = 1;   /* winstation_init: WinSta0\Default */
    }
}

static void test_desktop_at_user32_init( void )
{
    struct d16_proc first = { 0 }, game = { 0 }, child = { 1, 0, 0 };
    int session_init_done = 0;

    CHECK( w32ios_desktop_connect_due( 0, 0 ) );
    CHECK( !w32ios_desktop_connect_due( 1, 0 ) );
    CHECK( !w32ios_desktop_connect_due( 0, 1 ) );   /* once per process */

    d16_user32_init( &first, &session_init_done );   /* the session's first process */
    CHECK( first.has_desktop && !first.connects );
    /* a later program with no parent that never creates a window: has a desktop after user32
     * init (so its GetKeyState finds a queue on the server) */
    d16_user32_init( &game, &session_init_done );
    CHECK( game.has_desktop );
    CHECK_EQ( game.connects, 1 );
    d16_user32_init( &game, &session_init_done );    /* a second init doesn't repeat it */
    CHECK_EQ( game.connects, 1 );
    d16_user32_init( &child, &session_init_done );   /* a child inherits its parent's */
    CHECK( child.has_desktop && !child.connects );
}

/* item 17: which screen answers are logged */
static void test_screen_log( void )
{
    struct w32ios_screen_log log = { 0 };
    int partner = -1, is_height = -1;

    /* the first answer of each call, then only answers off the virtual monitor (or 96 dpi) */
    CHECK( w32ios_screen_log_due( &log, W32IOS_SCREEN_METRICS, 1280, 720, 1280, 720 ) );
    CHECK( !w32ios_screen_log_due( &log, W32IOS_SCREEN_METRICS, 1280, 720, 1280, 720 ) );
    CHECK( w32ios_screen_log_due( &log, W32IOS_SCREEN_METRICS, 3840, 2160, 1280, 720 ) );   /* differs */
    CHECK( !w32ios_screen_log_due( &log, W32IOS_SCREEN_METRICS, 3840, 2160, 1280, 720 ) );  /* same again */
    CHECK( !w32ios_screen_log_due( &log, W32IOS_SCREEN_METRICS, 1280, 720, 1280, 720 ) );
    CHECK( w32ios_screen_log_due( &log, W32IOS_SCREEN_MONITOR, 1280, 720, 1280, 720 ) );    /* its own first */
    CHECK( w32ios_screen_log_due( &log, W32IOS_SCREEN_DPI_SYSTEM, 288, 288, 96, 96 ) );
    CHECK( !w32ios_screen_log_due( &log, W32IOS_SCREEN_DPI_SYSTEM, 288, 288, 96, 96 ) );
    CHECK( w32ios_screen_log_due( &log, W32IOS_SCREEN_MODE_LIST, 1280, 720, 1280, 720 ) );
    CHECK( !w32ios_screen_log_due( &log, W32IOS_SCREEN_MODE_LIST, 800, 600, 1280, 720 ) );  /* the list: once */
    CHECK( !w32ios_screen_log_due( &log, W32IOS_SCREEN_CALLS, 1, 1, 2, 2 ) );
    CHECK( w32ios_screen_call_is_dpi( W32IOS_SCREEN_CAPS_DPI ) && !w32ios_screen_call_is_dpi( W32IOS_SCREEN_CAPS_RES ) );
    CHECK( !strcmp( w32ios_screen_call_name( W32IOS_SCREEN_DPI_MONITOR ), "GetDpiForMonitor" ) );

    /* the indexes and their other dimension */
    CHECK_EQ( w32ios_metric_call( 0, &partner, &is_height ), W32IOS_SCREEN_METRICS );
    CHECK( partner == 1 && !is_height );
    CHECK_EQ( w32ios_metric_call( 79, &partner, &is_height ), W32IOS_SCREEN_VIRTUAL );
    CHECK( partner == 78 && is_height );
    CHECK_EQ( w32ios_metric_call( 5, &partner, &is_height ), -1 );
    CHECK_EQ( w32ios_caps_call( 10, &partner, &is_height ), W32IOS_SCREEN_CAPS_RES );
    CHECK( partner == 8 && is_height );
    CHECK_EQ( w32ios_caps_call( 118, &partner, &is_height ), W32IOS_SCREEN_CAPS_DESKTOP );
    CHECK( partner == 117 && !is_height );
    CHECK_EQ( w32ios_caps_call( 90, &partner, &is_height ), W32IOS_SCREEN_CAPS_DPI );
    CHECK_EQ( w32ios_caps_call( 2, &partner, &is_height ), -1 );   /* TECHNOLOGY */
}

/* the top-level order the bridge gets: a model desktop (children topmost first) and the hook */
struct order_model
{
    uintptr_t windows[8];
    unsigned char visible[8];
    int n;
    uintptr_t last[8];
    int last_n, calls;
};

static void order_report( struct order_model *m, uintptr_t gone )
{
    unsigned char eligible[8];
    uintptr_t now[8];
    int i, count;

    for (i = 0; i < m->n; i++) eligible[i] = m->visible[i] && m->windows[i] != gone;
    count = w32ios_order_build( m->windows, eligible, m->n, now, 8 );
    if (!w32ios_order_changed( m->last, m->last_n, now, count )) return;
    memcpy( m->last, now, count * sizeof(now[0]) );
    m->last_n = count;
    m->calls++;
}

static void order_move_top( struct order_model *m, int index )
{
    uintptr_t w = m->windows[index];
    unsigned char v = m->visible[index];

    memmove( m->windows + 1, m->windows, index * sizeof(m->windows[0]) );
    memmove( m->visible + 1, m->visible, index );
    m->windows[0] = w;
    m->visible[0] = v;
}

static void test_toplevel_order( void )
{
    struct order_model m = { .n = 0, .last_n = -1 };
    const uintptr_t launcher = 0x1007e, game = 0x2009a, hidden = 0x3000;
    uintptr_t out[4];
    unsigned char eligible[4] = { 1, 0, 1, 1 };
    uintptr_t windows[4] = { 1, 2, 3, 4 };

    /* the list keeps the desktop's order and leaves out the others */
    CHECK_EQ( w32ios_order_build( windows, eligible, 4, out, 4 ), 3 );
    CHECK( out[0] == 1 && out[1] == 3 && out[2] == 4 );
    CHECK_EQ( w32ios_order_build( windows, eligible, 4, out, 2 ), 2 );   /* capped */
    CHECK( !w32ios_order_changed( NULL, -1, out, 0 ) );                  /* nothing yet, nothing reported */
    CHECK( w32ios_order_changed( out, 2, windows, 2 ) );

    /* create: a hidden window doesn't change the list, so no call */
    m.windows[0] = hidden; m.visible[0] = 0; m.n = 1;
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 0 );
    /* the launcher is created and shown: one call */
    memmove( m.windows + 1, m.windows, sizeof(m.windows[0]) ); memmove( m.visible + 1, m.visible, 1 );
    m.windows[0] = launcher; m.visible[0] = 1; m.n = 2;
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 1 );
    CHECK( m.last_n == 1 && m.last[0] == launcher );
    /* the game's window shown on top of it: one call, game first */
    memmove( m.windows + 1, m.windows, 2 * sizeof(m.windows[0]) ); memmove( m.visible + 1, m.visible, 2 );
    m.windows[0] = game; m.visible[0] = 1; m.n = 3;
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 2 );
    CHECK( m.last_n == 2 && m.last[0] == game && m.last[1] == launcher );
    /* no change (a move without a z-order change, or the same order again): no call */
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 2 );
    /* the launcher is brought to the top: order change */
    order_move_top( &m, 1 );
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 3 );
    CHECK( m.last[0] == launcher && m.last[1] == game );
    /* the launcher hides: it leaves the list */
    m.visible[0] = 0;
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 4 );
    CHECK( m.last_n == 1 && m.last[0] == game );
    /* shown again */
    m.visible[0] = 1;
    order_report( &m, 0 );
    CHECK_EQ( m.calls, 5 );
    /* destroyed: left out while it's still listed */
    order_report( &m, launcher );
    CHECK_EQ( m.calls, 6 );
    CHECK( m.last_n == 1 && m.last[0] == game );
    memmove( m.windows, m.windows + 1, (m.n - 1) * sizeof(m.windows[0]) );   /* now gone */
    memmove( m.visible, m.visible + 1, m.n - 1 );
    m.n--;
    /* the hidden window being destroyed changes nothing */
    order_report( &m, hidden );
    CHECK_EQ( m.calls, 6 );
}

/* the list from the server's desktop children: two processes' windows interleaved */
static void test_toplevel_order_two_processes( void )
{
    const uint32_t shown = 0x10CF0000, hidden_style = 0x00CF0000, minimized = 0x30CF0000, popup = 0x90000000;
    /* topmost first: the game (pid 116), the launcher's hidden tray window (pid 64), the game's
     * hidden helper (116), the launcher (64), a minimized window of 64, the game's splash popup */
    const uintptr_t windows[6] = { 0x2009a, 0x1008c, 0x200b0, 0x1007e, 0x10090, 0x200c4 };
    const uint32_t styles[6] = { shown, hidden_style, hidden_style, shown, minimized, popup };
    const char *left_out[6];
    unsigned char eligible[6];
    uintptr_t out[6], last[6];
    int i, count, last_n;

    for (i = 0; i < 6; i++) { left_out[i] = w32ios_order_left_out( 0, styles[i] ); eligible[i] = !left_out[i]; }
    count = w32ios_order_build( windows, eligible, 6, out, 6 );
    /* the game's activation reports its window above the launcher's, whatever process asks */
    CHECK_EQ( count, 3 );
    CHECK( out[0] == 0x2009a && out[1] == 0x1007e && out[2] == 0x200c4 );
    CHECK( !strcmp( left_out[1], "hidden" ) && !strcmp( left_out[4], "minimized" ) );
    CHECK( !w32ios_order_left_out( 0, popup ) );
    CHECK( !strcmp( w32ios_order_left_out( 0, 0x50000000 ), "child" ) );
    CHECK( !strcmp( w32ios_order_left_out( 1, shown ), "destroyed" ) );

    /* the launcher's process asks next, same server list: no change, no call */
    memcpy( last, out, count * sizeof(out[0]) );
    last_n = count;
    CHECK( !w32ios_order_changed( last, last_n, out, count ) );
    /* the launcher's window comes to the top (a click): changed */
    {
        const uintptr_t raised[3] = { 0x1007e, 0x2009a, 0x200c4 };
        CHECK( w32ios_order_changed( last, last_n, raised, 3 ) );
    }
    /* the game's window is destroyed: the launcher stays */
    eligible[0] = !w32ios_order_left_out( 1, styles[0] );
    count = w32ios_order_build( windows, eligible, 6, out, 6 );
    CHECK( count == 2 && out[0] == 0x1007e && out[1] == 0x200c4 );
}

/* frames and style-only changes */
static void test_frame_visibility( void )
{
    const uint32_t shown = 0x10CF0000, hidden = 0x00CF0000, minimized = 0x30CF0000;

    /* a window created hidden (SWP flags without SHOWWINDOW, a 119x34 rectangle) isn't visible */
    CHECK( !w32ios_frame_visible( 0, hidden, 0 ) );
    CHECK( w32ios_frame_visible( 0, shown, 0 ) );
    CHECK( !w32ios_frame_visible( 1, shown, 0 ) );        /* SWP_HIDEWINDOW */
    CHECK( !w32ios_frame_visible( 0, minimized, 0 ) );
    CHECK( !w32ios_frame_visible( 0, shown, 1 ) );        /* empty rectangle */

    /* WS_VISIBLE or WS_MINIMIZE toggled by the style alone */
    CHECK( !strcmp( w32ios_style_event( hidden, shown ), "shown" ) );
    CHECK( !strcmp( w32ios_style_event( shown, hidden ), "hidden" ) );
    CHECK( !strcmp( w32ios_style_event( shown, minimized ), "minimized" ) );
    CHECK( !strcmp( w32ios_style_event( minimized, shown ), "restored" ) );
    CHECK( !w32ios_style_event( shown, shown | 0x00040000 ) );   /* WS_THICKFRAME only */
    CHECK( !w32ios_style_event( shown, shown ) );
}

/* the locked take-and-report step */
struct order_fake
{
    pthread_mutex_t server_lock;
    uintptr_t generation;      /* the server's list changes every time it's read */
    uintptr_t reported[4096];
    int n_reported;
    int static_list;           /* 1: the same list every time */
};

static int order_fake_take( void *ctx, uintptr_t *out, int max )
{
    struct order_fake *f = ctx;

    (void)max;
    pthread_mutex_lock( &f->server_lock );
    out[0] = f->static_list ? 7 : ++f->generation;
    pthread_mutex_unlock( &f->server_lock );
    return 1;
}

static void order_fake_report( void *ctx, const uintptr_t *list, int n )
{
    struct order_fake *f = ctx;

    if (n == 1 && f->n_reported < 4096) f->reported[f->n_reported++] = list[0];
}

static struct w32ios_order_state order_test_state = { PTHREAD_MUTEX_INITIALIZER, { 0 }, -1 };
static struct order_fake order_fake = { PTHREAD_MUTEX_INITIALIZER, 0, { 0 }, 0, 0 };

static void *order_thread( void *arg )
{
    int i;

    (void)arg;
    for (i = 0; i < 500; i++) w32ios_order_update( &order_test_state, order_fake_take, order_fake_report, &order_fake );
    return NULL;
}

static void test_order_update( void )
{
    pthread_t threads[4];
    int i, increasing = 1;

    /* unchanged: one report, then none */
    order_fake.static_list = 1;
    CHECK( w32ios_order_update( &order_test_state, order_fake_take, order_fake_report, &order_fake ) );
    CHECK( !w32ios_order_update( &order_test_state, order_fake_take, order_fake_report, &order_fake ) );
    CHECK_EQ( order_fake.n_reported, 1 );

    /* four threads, a list that changes at every read: reports arrive in the order taken */
    order_fake.static_list = 0;
    order_fake.n_reported = 0;
    for (i = 0; i < 4; i++) pthread_create( &threads[i], NULL, order_thread, NULL );
    for (i = 0; i < 4; i++) pthread_join( threads[i], NULL );
    CHECK_EQ( order_fake.n_reported, 2000 );
    for (i = 1; i < order_fake.n_reported; i++)
        if (order_fake.reported[i] <= order_fake.reported[i - 1]) increasing = 0;
    CHECK( increasing );
}

/* the desktop window in the process its handle entry names, and what that changes there */
struct launcher_model { int frame_visible, in_order; uint32_t style; };

/* pWindowPosChanged: the style is already stored */
static void lm_pos_changed( struct launcher_model *m, int hiding )
{
    m->frame_visible = w32ios_frame_visible( hiding, m->style, 0 );
    m->in_order = !w32ios_order_left_out( 0, m->style );
}

/* pSetWindowStyle from a style-only change */
static void lm_style_changed( struct launcher_model *m, uint32_t old_style )
{
    if (!w32ios_style_event( old_style, m->style )) return;
    m->frame_visible = w32ios_frame_visible( 0, m->style, 0 );
    m->in_order = !w32ios_order_left_out( 0, m->style );
}

static void test_desktop_win_ptr( void )
{
    const uint32_t shown = 0x10CF0000, hidden = 0x00CF0000;
    struct launcher_model m = { 0, 0, hidden };
    unsigned char eligible[2];
    uintptr_t windows[2] = { 0x1007e, 0x2009a }, out[2];
    uint32_t styles[2];

    /* the rule */
    CHECK_EQ( w32ios_win_ptr_kind( W32IOS_WINPTR_NONE, 1 ), W32IOS_WINPTR_DESKTOP );   /* its own desktop */
    CHECK_EQ( w32ios_win_ptr_kind( W32IOS_WINPTR_NONE, 0 ), W32IOS_WINPTR_NONE );      /* any other handle */
    CHECK_EQ( w32ios_win_ptr_kind( W32IOS_WINPTR_OTHER, 1 ), W32IOS_WINPTR_DESKTOP );  /* upstream's case */
    CHECK_EQ( w32ios_win_ptr_kind( W32IOS_WINPTR_OTHER, 0 ), W32IOS_WINPTR_OTHER );
    CHECK_EQ( w32ios_win_ptr_kind( W32IOS_WINPTR_OBJECT, 0 ), W32IOS_WINPTR_OBJECT );

    /* the launcher's window, now shown and hidden through SetWindowPos, while a style-only
     * change may also arrive: every hide report leaves the frame hidden, in either order */
    m.style = shown;  lm_pos_changed( &m, 0 );
    CHECK( m.frame_visible && m.in_order );
    m.style = hidden; lm_pos_changed( &m, 1 );            /* SWP_HIDEWINDOW */
    CHECK( !m.frame_visible && !m.in_order );
    lm_style_changed( &m, hidden );                        /* a late style report with no change: nothing */
    CHECK( !m.frame_visible && !m.in_order );
    lm_style_changed( &m, shown );                         /* a style report of the same hide */
    CHECK( !m.frame_visible && !m.in_order );
    m.style = shown;  lm_style_changed( &m, hidden );      /* the other order: shown by style ... */
    m.style = hidden; lm_style_changed( &m, shown );       /* ... hidden by style ... */
    lm_pos_changed( &m, 1 );                               /* ... and the SetWindowPos of the same hide */
    CHECK( !m.frame_visible && !m.in_order );

    /* a z-order move of the hidden launcher (pWindowPosChanged without SWP_NOZORDER) doesn't put
     * it back: the list from the server leaves it out by its style */
    lm_pos_changed( &m, 0 );
    CHECK( !m.frame_visible );
    styles[0] = m.style; styles[1] = shown;               /* the launcher above the game in z-order */
    eligible[0] = !w32ios_order_left_out( 0, styles[0] );
    eligible[1] = !w32ios_order_left_out( 0, styles[1] );
    CHECK_EQ( w32ios_order_build( windows, eligible, 2, out, 2 ), 1 );
    CHECK_EQ( out[0], 0x2009a );

    /* foreground: shown again while the game holds it, the launcher's window doesn't take it
     * (item 15 only takes an absent foreground) */
    CHECK( !w32ios_first_show_due( 1, w32ios_first_show_qualifies( 1, shown, 0, 0, 650, 500 ), 0 ) );
}

/* which window sizes the size log reports */
static void test_large_size( void )
{
    CHECK( w32ios_larger_than_monitor( 3840, 2160, 1280, 720 ) );   /* three times: the display scale */
    CHECK( w32ios_larger_than_monitor( 1920, 1080, 1280, 720 ) );
    CHECK( w32ios_larger_than_monitor( 1280, 2160, 1280, 720 ) );   /* taller only */
    CHECK( !w32ios_larger_than_monitor( 1292, 732, 1280, 720 ) );   /* a frame around the screen */
    CHECK( !w32ios_larger_than_monitor( 1344, 784, 1280, 720 ) );   /* the 64-pixel allowance */
    CHECK( w32ios_larger_than_monitor( 1345, 720, 1280, 720 ) );
    CHECK( !w32ios_larger_than_monitor( 640, 480, 1280, 720 ) );
}

static void test_pp_table( void )
{
    static struct w32ios_pp_table table;
    char pebs[W32IOS_PP_SLOTS + 2];
    int i, index, reuse;

    memset( &table, 0, sizeof(table) );
    CHECK_EQ( w32ios_pp_find( &table, &pebs[0], 1 ), -1 );

    index = w32ios_pp_pick( &table, &pebs[0], 1, NULL, NULL, &reuse );
    CHECK_EQ( index, 0 );
    CHECK_EQ( reuse, 0 );
    w32ios_pp_begin( &table, index );
    CHECK( table.slot[index].seq & 1 );                       /* readers skip it */
    CHECK_EQ( w32ios_pp_find( &table, &pebs[0], 1 ), -1 );
    w32ios_pp_publish( &table, index, &pebs[0], 1 );
    CHECK( !(table.slot[index].seq & 1) );
    CHECK_EQ( w32ios_pp_find( &table, &pebs[0], 1 ), 0 );
    CHECK_EQ( w32ios_pp_find( &table, &pebs[0], 2 ), -1 );    /* keyed by PEB and process id */

    index = w32ios_pp_pick( &table, &pebs[0], 1, NULL, NULL, &reuse );
    CHECK_EQ( index, 0 );
    CHECK_EQ( reuse, 1 );

    index = w32ios_pp_pick( &table, &pebs[1], 2, NULL, NULL, &reuse );
    CHECK_EQ( index, 1 );
    w32ios_pp_publish( &table, index, &pebs[1], 2 );
    CHECK_EQ( w32ios_pp_find( &table, &pebs[1], 2 ), 1 );

    /* fill every slot */
    for (i = 2; i < W32IOS_PP_SLOTS; i++)
    {
        index = w32ios_pp_pick( &table, &pebs[i], 100 + i, NULL, NULL, &reuse );
        CHECK_EQ( index, i );
        w32ios_pp_publish( &table, index, &pebs[i], 100 + i );
    }
    for (i = 0; i < W32IOS_PP_SLOTS; i++) slot_pebs[i] = &pebs[i];

    /* full: a new process gets nothing while every process lives */
    dead_slot = -1;
    CHECK_EQ( w32ios_pp_pick( &table, &pebs[W32IOS_PP_SLOTS], 999, fake_is_dead, NULL, &reuse ), -1 );
    CHECK_EQ( w32ios_pp_pick( &table, &pebs[W32IOS_PP_SLOTS], 999, NULL, NULL, &reuse ), -1 );
    /* ... a slot whose process ended is recycled */
    dead_slot = 5;
    CHECK_EQ( w32ios_pp_pick( &table, &pebs[W32IOS_PP_SLOTS], 999, fake_is_dead, NULL, &reuse ), 5 );
    CHECK_EQ( reuse, 0 );
    /* ... and a new process at a dead one's PEB takes its slot first */
    CHECK_EQ( w32ios_pp_pick( &table, &pebs[7], 555, fake_is_dead, NULL, &reuse ), 7 );
    w32ios_pp_begin( &table, 7 );
    w32ios_pp_publish( &table, 7, &pebs[7], 555 );
    CHECK_EQ( w32ios_pp_find( &table, &pebs[7], 555 ), 7 );
    CHECK_EQ( w32ios_pp_find( &table, &pebs[7], 107 ), -1 );   /* the old one is gone */
}

static void test_client_procs( void )
{
    static w32ios_proc_pair global[17];
    static struct w32ios_client_procs own;
    int a, b, c;

    global[3][1] = &a;
    own.procs[3][0] = &b;
    own.procs[4][1] = &c;

    /* a process that didn't fill its table answers with the global one */
    CHECK( w32ios_procs_table( &own, global ) == global );
    CHECK( w32ios_procs_table( NULL, global ) == global );
    own.set = 1;
    CHECK( w32ios_procs_table( &own, global ) == own.procs );

    /* matching uses the caller's table, either flavour */
    CHECK_EQ( w32ios_procs_match( own.procs, 17, &b ), 3 );
    CHECK_EQ( w32ios_procs_match( own.procs, 17, &c ), 4 );
    CHECK_EQ( w32ios_procs_match( own.procs, 17, &a ), -1 );
    CHECK_EQ( w32ios_procs_match( global, 17, &a ), 3 );
    CHECK_EQ( w32ios_procs_match( own.procs, 17, NULL ), -1 );
    CHECK_EQ( w32ios_procs_match( own.procs, 4, &c ), -1 );   /* only the first count entries */

    /* handles from entries */
    CHECK_EQ( w32ios_procs_index( own.procs, 17, &own.procs[5] ), 5 );
    CHECK_EQ( w32ios_procs_index( own.procs, 17, &global[5] ), -1 );
    CHECK_EQ( w32ios_procs_index( own.procs, 17, &own.procs[17] ), -1 );
}

static void test_builtin_action( void )
{
    CHECK_EQ( w32ios_builtin_action( 1, 0, 7 ), W32IOS_BUILTIN_SKIP );
    CHECK_EQ( w32ios_builtin_action( 1, 9, 7 ), W32IOS_BUILTIN_SKIP );
    CHECK_EQ( w32ios_builtin_action( 0, 7, 7 ), W32IOS_BUILTIN_SKIP );     /* re-entry */
    CHECK_EQ( w32ios_builtin_action( 0, 9, 7 ), W32IOS_BUILTIN_WAIT );
    CHECK_EQ( w32ios_builtin_action( 0, 0, 7 ), W32IOS_BUILTIN_REGISTER );
}

static void test_ceiling( void )
{
    CHECK_EQ( w32ios_ceiling( 0, 0x7ffeffffull ), 0 );
    CHECK_EQ( w32ios_ceiling( 1, 0x7ffeffffull ), 0x7fffffffll );
    CHECK_EQ( w32ios_ceiling( 1, 0xfffeffffull ), 0xffffffffll );
    CHECK_EQ( w32ios_ceiling( 1, 0 ), 0x7fffffffll );
}

static void test_winproc_handle( void )
{
    uint64_t base = 0x300000000ull;

    CHECK_EQ( w32ios_winproc_handle( base + 0xffff0012ull, base, 1 ), 0xffff0012ll );
    CHECK_EQ( w32ios_winproc_handle( base + 0xffff0012ull, base, 0 ), (long long)(base + 0xffff0012ull) );
    CHECK_EQ( w32ios_winproc_handle( base + 0xffff0012ull, 0, 1 ), (long long)(base + 0xffff0012ull) );
    CHECK_EQ( w32ios_winproc_handle( 0xffff0012ull, base, 1 ), 0xffff0012ll );       /* already a handle */
    CHECK_EQ( w32ios_winproc_handle( base + 0x12345678ull, base, 1 ), (long long)(base + 0x12345678ull) );
    CHECK_EQ( w32ios_winproc_handle( base + 0x1ffff0012ull, base, 1 ), (long long)(base + 0x1ffff0012ull) );
    CHECK_EQ( w32ios_winproc_handle( 0x200ffff0012ull, base, 1 ), 0x200ffff0012ll );  /* far above */
    CHECK_EQ( w32ios_winproc_handle( base - 0x10000ull, base, 1 ), (long long)(base - 0x10000ull) );
}

/* ---------------------------------------------------------------- Part F */

static struct pgios_gamepad fake_pad;
static int fake_rumble, vib_index = -1;
static uint16_t vib_left, vib_right;

static int fake_get_state( int index, void *out )
{
    memcpy( out, &fake_pad, sizeof(fake_pad) );
    return fake_pad.connected;
}

static void fake_set_vibration( int index, uint16_t left, uint16_t right )
{
    vib_index = index;
    vib_left = left;
    vib_right = right;
}

static int fake_rumble_caps( void ) { return fake_rumble; }

static void test_xinput( void )
{
    const struct w32ios_pad_source src = { fake_get_state, fake_set_vibration, fake_rumble_caps };
    unsigned char buffer[32];
    struct w32ios_xinput_state state;
    struct w32ios_xinput_capabilities caps;
    struct w32ios_xinput_vibration vib = { 0x1111, 0x2222 };

    memset( &fake_pad, 0, sizeof(fake_pad) );
    fake_pad.packet = 7;
    fake_pad.buttons = 0x1234;
    fake_pad.left_trigger = 10;
    fake_pad.right_trigger = 20;
    fake_pad.lx = 1;
    fake_pad.ly = -2;
    fake_pad.rx = 3;
    fake_pad.ry = -4;
    fake_pad.connected = 1;

    /* State: exactly 16 bytes */
    memset( buffer, 0xcc, sizeof(buffer) );
    CHECK_EQ( w32ios_gamepad_answer( &src, 0 | (W32IOS_PAD_STATE << 8), buffer ), 1 );
    memcpy( &state, buffer, sizeof(state) );
    CHECK_EQ( state.dwPacketNumber, 7 );
    CHECK_EQ( state.Gamepad.wButtons, 0x1234 );
    CHECK_EQ( state.Gamepad.bLeftTrigger, 10 );
    CHECK_EQ( state.Gamepad.bRightTrigger, 20 );
    CHECK_EQ( state.Gamepad.sThumbLX, 1 );
    CHECK_EQ( state.Gamepad.sThumbLY, -2 );
    CHECK_EQ( state.Gamepad.sThumbRX, 3 );
    CHECK_EQ( state.Gamepad.sThumbRY, -4 );
    CHECK_EQ( buffer[16], 0xcc );
    /* the byte layout of XINPUT_STATE */
    CHECK_EQ( buffer[0], 7 );
    CHECK_EQ( buffer[4], 0x34 );
    CHECK_EQ( buffer[5], 0x12 );
    CHECK_EQ( buffer[6], 10 );
    CHECK_EQ( buffer[7], 20 );

    /* bad index, no buffer, disconnected */
    CHECK_EQ( w32ios_gamepad_answer( &src, 4, buffer ), 0 );
    CHECK_EQ( w32ios_gamepad_answer( &src, 0, NULL ), 0 );
    CHECK_EQ( w32ios_gamepad_answer( &src, 3 | (7 << 8), buffer ), 0 );   /* unknown operation */
    fake_pad.connected = 0;
    CHECK_EQ( w32ios_gamepad_answer( &src, 1, buffer ), 0 );
    CHECK_EQ( w32ios_gamepad_answer( &src, 1 | (W32IOS_PAD_CAPS << 8), buffer ), 0 );
    fake_pad.connected = 1;

    /* Caps: 20 bytes */
    memset( buffer, 0xcc, sizeof(buffer) );
    fake_rumble = 1;
    CHECK_EQ( w32ios_gamepad_answer( &src, 2 | (W32IOS_PAD_CAPS << 8), buffer ), 1 );
    memcpy( &caps, buffer, sizeof(caps) );
    CHECK_EQ( caps.Type, 1 );
    CHECK_EQ( caps.SubType, 1 );
    CHECK_EQ( caps.Flags, 0 );
    CHECK_EQ( caps.Gamepad.wButtons, 0xf3ff );
    CHECK_EQ( caps.Gamepad.bLeftTrigger, 0xff );
    CHECK_EQ( caps.Gamepad.bRightTrigger, 0xff );
    CHECK_EQ( (uint16_t)caps.Gamepad.sThumbLX, 0xffc0 );
    CHECK_EQ( (uint16_t)caps.Gamepad.sThumbRY, 0xffc0 );
    CHECK_EQ( caps.Vibration.wLeftMotorSpeed, 0xff );
    CHECK_EQ( caps.Vibration.wRightMotorSpeed, 0xff );
    CHECK_EQ( buffer[20], 0xcc );
    fake_rumble = 0;
    CHECK_EQ( w32ios_gamepad_answer( &src, 2 | (W32IOS_PAD_CAPS << 8), buffer ), 1 );
    memcpy( &caps, buffer, sizeof(caps) );
    CHECK_EQ( caps.Vibration.wLeftMotorSpeed, 0 );

    /* SetVibration */
    CHECK_EQ( w32ios_gamepad_answer( &src, 3 | (W32IOS_PAD_VIBRATION << 8), &vib ), 1 );
    CHECK_EQ( vib_index, 3 );
    CHECK_EQ( vib_left, 0x1111 );
    CHECK_EQ( vib_right, 0x2222 );

    CHECK_EQ( sizeof(struct pgios_gamepad), 20 );
}

/* ---------------------------------------------------------------- Part D */

static int wide_equals( const w32ios_wchar *w, const char *s )
{
    while (*s) if (*w++ != (unsigned char)*s++) return 0;
    return !*w;
}

static void test_kmt( void )
{
    const struct w32ios_kmt_adapter_desc desc = { 0x106b, 0x0001, 4096ull << 20, 0x00230000000a03e8ull, "Apple GPU" };
    static struct w32ios_kmt_adapter_registry_info reg;
    static struct w32ios_kmt_driver_description descr;
    uint32_t status, value, small = 0;

    CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_OTHER, &value, sizeof(value), &desc, &status ), 0 );

    CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_DRIVERVERSION, &value, sizeof(value), &desc, &status ), 1 );
    CHECK_EQ( status, W32IOS_STATUS_SUCCESS );
    CHECK_EQ( value, 3100 );
    CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_DRIVERVERSION, &small, 2, &desc, &status ), 1 );
    CHECK_EQ( status, W32IOS_STATUS_INVALID_PARAMETER );

    {
        struct w32ios_kmt_driver_version v;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_UMD_DRIVER_VERSION, &v, sizeof(v), &desc, &status ), 1 );
        CHECK_EQ( v.DriverVersion, 0x00230000000a03e8ll );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_KMD_DRIVER_VERSION, &v, sizeof(v), &desc, &status ), 1 );
        CHECK_EQ( v.DriverVersion, 0x00230000000a03e8ll );
    }
    {
        struct w32ios_kmt_adapter_type t;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_ADAPTERTYPE, &t, sizeof(t), &desc, &status ), 1 );
        CHECK_EQ( t.Value, 0x3 );   /* render + display, not software */
    }
    {
        struct w32ios_kmt_wddm_2_0_caps c20;
        struct w32ios_kmt_wddm_2_7_caps c27;
        struct w32ios_kmt_wddm_2_9_caps c29;
        struct w32ios_kmt_wddm_3_0_caps c30;
        struct w32ios_kmt_wddm_3_1_caps c31;
        struct w32ios_kmt_wddm_1_2_caps c12;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_WDDM_2_0_CAPS, &c20, sizeof(c20), &desc, &status ), 1 );
        CHECK_EQ( c20.Value, 0x3 );   /* 64-bit atomics, GPU MMU */
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_WDDM_2_7_CAPS, &c27, sizeof(c27), &desc, &status ), 1 );
        CHECK_EQ( c27.Value, 0x3 );   /* hardware scheduling supported and enabled */
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_WDDM_2_9_CAPS, &c29, sizeof(c29), &desc, &status ), 1 );
        CHECK_EQ( c29.Value, 0x6 );   /* support state stable, enabled */
        c30.Value = c31.Value = 0xffffffff;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_WDDM_3_0_CAPS, &c30, sizeof(c30), &desc, &status ), 1 );
        CHECK_EQ( c30.Value, 0 );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_WDDM_3_1_CAPS, &c31, sizeof(c31), &desc, &status ), 1 );
        CHECK_EQ( c31.Value, 0 );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_WDDM_1_2_CAPS, &c12, sizeof(c12), &desc, &status ), 1 );
        CHECK_EQ( c12.GraphicsPreemptionGranularity, 200 );
        CHECK( c12.Value & 0x80 );   /* hardware cursor */
    }
    {
        struct w32ios_kmt_physical_adapter_count c;
        struct w32ios_kmt_query_device_ids ids = { 0 };
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_PHYSICALADAPTERCOUNT, &c, sizeof(c), &desc, &status ), 1 );
        CHECK_EQ( c.Count, 1 );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_PHYSICALADAPTERDEVICEIDS, &ids, sizeof(ids), &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_SUCCESS );
        CHECK_EQ( ids.DeviceIds.VendorID, 0x106b );
        CHECK_EQ( ids.DeviceIds.DeviceID, 0x0001 );
        CHECK_EQ( ids.DeviceIds.SubSystemID, 0 );
        ids.PhysicalAdapterIndex = 1;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_PHYSICALADAPTERDEVICEIDS, &ids, sizeof(ids), &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_INVALID_PARAMETER );
    }
    {
        struct w32ios_kmt_adapter_address a = { 9, 9, 9 };
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_ADAPTERADDRESS, &a, sizeof(a), &desc, &status ), 1 );
        CHECK( !a.BusNumber && !a.DeviceNumber && !a.FunctionNumber );
    }
    {
        struct w32ios_kmt_segment_size s;
        struct w32ios_kmt_segment_group_size g = { 0 };
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_GETSEGMENTSIZE, &s, sizeof(s), &desc, &status ), 1 );
        CHECK_EQ( s.DedicatedVideoMemorySize, 4096ll << 20 );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_GETSEGMENTGROUPSIZE, &g, sizeof(g), &desc, &status ), 1 );
        CHECK_EQ( g.LocalMemory, 4096ll << 20 );
        CHECK_EQ( g.LegacyInfo.DedicatedVideoMemorySize, 4096ll << 20 );
        g.PhysicalAdapterIndex = 2;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_GETSEGMENTGROUPSIZE, &g, sizeof(g), &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_INVALID_PARAMETER );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_GETSEGMENTSIZE, &s, sizeof(s) - 1, &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_INVALID_PARAMETER );
    }
    CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_ADAPTERREGISTRYINFO, &reg, sizeof(reg), &desc, &status ), 1 );
    CHECK( wide_equals( reg.AdapterString, "Apple GPU" ) );
    CHECK( wide_equals( reg.BiosString, "Apple GPU" ) );
    CHECK( wide_equals( reg.ChipType, "Apple GPU" ) );
    CHECK( wide_equals( reg.DacType, "Integrated RAMDAC" ) );
    CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_DRIVER_DESCRIPTION, &descr, sizeof(descr), &desc, &status ), 1 );
    CHECK( wide_equals( descr.DriverDescription, "Apple GPU" ) );
    {
        struct w32ios_kmt_node_metadata n = { 0 };
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_NODEMETADATA, &n, sizeof(n), &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_SUCCESS );
        CHECK_EQ( n.EngineType, W32IOS_ENGINE_TYPE_3D );
        CHECK( wide_equals( n.FriendlyName, "3D" ) );
        CHECK_EQ( n.GpuMmuSupported, 1 );
        n.NodeOrdinalAndAdapterIndex = 1;
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_NODEMETADATA, &n, sizeof(n), &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_INVALID_PARAMETER );
        n.NodeOrdinalAndAdapterIndex = 0x10000;   /* adapter index in the high half: node 0 */
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_NODEMETADATA, &n, sizeof(n), &desc, &status ), 1 );
        CHECK_EQ( status, W32IOS_STATUS_SUCCESS );
    }
    {
        struct w32ios_kmt_adapter_perfdata p = { 0 };
        struct w32ios_kmt_adapter_perfdata_caps pc = { 0 };
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_ADAPTERPERFDATA, &p, sizeof(p), &desc, &status ), 1 );
        CHECK_EQ( p.Temperature, 380 );
        CHECK( p.MemoryFrequency <= p.MaxMemoryFrequency );
        CHECK_EQ( w32ios_kmt_answer( W32IOS_QAI_ADAPTERPERFDATA_CAPS, &pc, sizeof(pc), &desc, &status ), 1 );
        CHECK( pc.TemperatureWarning < pc.TemperatureMax );
        CHECK( p.MemoryBandwidth <= pc.MaxMemoryBandwidth );
    }
}

static void test_luid( void )
{
    CHECK_EQ( w32ios_luid_from_registry_id( 0x0102030405060708ull ), 0x0807060504030201ll );
}

/* ---------------------------------------------------------------- helpers */

static void test_parse_bool( void )
{
    CHECK( w32ios_parse_bool( "1", 0 ) && w32ios_parse_bool( "on", 0 ) && w32ios_parse_bool( "TRUE", 0 ) &&
           w32ios_parse_bool( "yes", 0 ) );
    CHECK( !w32ios_parse_bool( "0", 1 ) && !w32ios_parse_bool( "off", 1 ) && !w32ios_parse_bool( "False", 1 ) );
    CHECK( w32ios_parse_bool( "maybe", 1 ) && !w32ios_parse_bool( "maybe", 0 ) );
    CHECK( !w32ios_parse_bool( NULL, 0 ) && w32ios_parse_bool( "", 1 ) );
}

int main( void )
{
    test_modes();
    test_mode_decision();
    test_device_names();
    test_driver_version();
    test_session_default();
    test_launch_size();
    test_user_program();
    test_cursor();
    test_extended_key();
    test_log_event();
    test_diag();
    test_slicing();
    test_rects();
    test_pp_table();
    test_init_user_mark();
    test_toplevel_report();
    test_first_show();
    test_desktop_at_user32_init();
    test_screen_log();
    test_toplevel_order();
    test_toplevel_order_two_processes();
    test_frame_visibility();
    test_order_update();
    test_desktop_win_ptr();
    test_large_size();
    test_client_procs();
    test_builtin_action();
    test_ceiling();
    test_winproc_handle();
    test_xinput();
    test_kmt();
    test_luid();
    test_parse_bool();

    printf( "%d checks, %d failures\n", checks, failures );
    return failures ? 1 : 0;
}
