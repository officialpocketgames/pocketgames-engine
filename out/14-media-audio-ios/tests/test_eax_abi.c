// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 6 item 12: EAX property layouts (openal-unix/eax_abi.c). The expected sizes are
// worked out by hand from OpenAL Soft 1.24.3's structures: 4-byte fields on Windows; on iOS
// (LP64) long and unsigned long are 8 bytes aligned to 8.

#include <stdint.h>
#include <string.h>

#include "check.h"
#include "eax_abi.h"

/* a GUID as it lies in memory */
static void guid_bytes( uint8_t out[16], uint32_t d1, uint16_t d2, uint16_t d3, const uint8_t d4[8] )
{
    out[0] = (uint8_t)d1; out[1] = (uint8_t)(d1 >> 8); out[2] = (uint8_t)(d1 >> 16); out[3] = (uint8_t)(d1 >> 24);
    out[4] = (uint8_t)d2; out[5] = (uint8_t)(d2 >> 8); out[6] = (uint8_t)d3; out[7] = (uint8_t)(d3 >> 8);
    memcpy( out + 8, d4, 8 );
}

int main( void )
{
    static const uint8_t slot0_d4[8] = { 0x84, 0xB0, 0x1B, 0xAE, 0x0E, 0xF7, 0x1A, 0xBC };
    static const uint8_t src5_d4[8] = { 0x8E, 0x64, 0x2F, 0x09, 0xCA, 0x05, 0xDE, 0xE1 };
    static const uint8_t buf2_d4[8] = { 0x99, 0xE5, 0x00, 0x00, 0xE8, 0xD8, 0xC7, 0x22 };
    static const uint8_t reverb_d4[8] = { 0xB0, 0xB6, 0x83, 0x2E, 0xCC, 0x18, 0x22, 0xDF };
    uint8_t slot0[16], src5[16], buf2[16], reverb[16], other[16];
    struct eax_set set;
    const char *l;
    int array;

    guid_bytes( slot0, 0x91F9590F, 0xC388, 0x407A, slot0_d4 );
    guid_bytes( src5, 0x5EDF82F0, 0x24A7, 0x4F38, src5_d4 );
    guid_bytes( buf2, 0x0306A6A7, 0xB224, 0x11D2, buf2_d4 );
    guid_bytes( reverb, 0x0CF95C8F, 0xA3CC, 0x4849, reverb_d4 );
    memset( other, 0x5a, sizeof(other) );

    /* property sets by GUID */
    set = eax_classify( slot0 );
    CHECK_INT( set.kind, EAXK_FXSLOT );
    CHECK_INT( set.version, 5 );
    CHECK_INT( set.slot, 0 );
    CHECK( !strcmp( set.name, "EAXPROPERTYID_EAX50_FXSlot0" ) );
    CHECK_INT( eax_classify( other ).kind, EAXK_UNKNOWN );
    CHECK( !strcmp( eax_effect_name( reverb ), "EAX_REVERB_EFFECT" ) );

    /* FX slot ALLPARAMETERS: EAX50FXSLOTPROPERTIES, 36 bytes on Windows, 56 here */
    l = eax_layout( &set, 0x10001, NULL, &array );
    CHECK( l && !strcmp( l, "gllulf" ) && !array );
    CHECK_INT( eax_layout_size( l, 0 ), 36 );
    CHECK_INT( eax_layout_size( l, 1 ), 56 );
    l = eax_layout( &set, 0x10003, NULL, &array );          /* VOLUME: a long */
    CHECK_INT( eax_layout_size( l, 0 ), 4 );
    CHECK_INT( eax_layout_size( l, 1 ), 8 );
    CHECK( eax_layout_differs( l ) );
    CHECK( !eax_layout_differs( eax_layout( &set, 0x10007, NULL, &array ) ) );   /* a float */
    /* the slot's effect: reverb (EAXREVERBPROPERTIES, 112 / 144); unknown effect: no layout */
    l = eax_layout( &set, 1, reverb, &array );
    CHECK_INT( eax_layout_size( l, 0 ), 112 );
    CHECK_INT( eax_layout_size( l, 1 ), 144 );
    CHECK( !strcmp( eax_layout( &set, 13, reverb, &array ), "v" ) );   /* REFLECTIONSPAN */
    CHECK( !strcmp( eax_layout( &set, 14, reverb, &array ), "l" ) );   /* REVERB */
    CHECK( !strcmp( eax_layout( &set, 25, reverb, &array ), "u" ) );   /* FLAGS, the last */
    CHECK( eax_layout( &set, 26, reverb, &array ) == NULL );
    CHECK( eax_layout( &set, 1, NULL, &array ) == NULL );

    /* EAX 5 source: ALLPARAMETERS 76 / 128; a deferred DIRECT is a long; sends are arrays */
    set = eax_classify( src5 );
    l = eax_layout( &set, 1, NULL, &array );
    CHECK_INT( eax_layout_size( l, 0 ), 76 );
    CHECK_INT( eax_layout_size( l, 1 ), 128 );
    CHECK( !strcmp( eax_layout( &set, 0x80000005u, NULL, &array ), "l" ) );
    l = eax_layout( &set, 24, NULL, &array );
    CHECK( l && array );
    CHECK_INT( eax_layout_size( l, 0 ), 48 );                /* EAXSOURCEALLSENDPROPERTIES */
    CHECK_INT( eax_layout_size( l, 1 ), 72 );
    CHECK( eax_layout( &set, 29, NULL, &array ) && array );   /* speaker levels */
    CHECK( eax_layout( &set, 31, NULL, &array ) == NULL );

    /* EAX 2 buffer: EAX20BUFFERPROPERTIES 52 / 96 */
    set = eax_classify( buf2 );
    CHECK_INT( set.kind, EAXK_SOURCE );
    l = eax_layout( &set, 1, NULL, &array );
    CHECK_INT( eax_layout_size( l, 0 ), 52 );
    CHECK_INT( eax_layout_size( l, 1 ), 96 );

    /* conversion: EAX40FXSLOTPROPERTIES there and back, longs sign-extended */
    {
        uint8_t win[28], native[40], back[28];
        int32_t vol = -500, lock = 1;
        uint32_t flags = 3;
        int64_t nvol, nlock;
        uint64_t nflags;

        memcpy( win, reverb, 16 );
        memcpy( win + 16, &vol, 4 );
        memcpy( win + 20, &lock, 4 );
        memcpy( win + 24, &flags, 4 );
        eax_to_native( "gllu", win, 1, native );
        CHECK_MEM( native, reverb, 16 );
        memcpy( &nvol, native + 16, 8 );
        memcpy( &nlock, native + 24, 8 );
        memcpy( &nflags, native + 32, 8 );
        CHECK_INT( nvol, -500 );
        CHECK_INT( nlock, 1 );
        CHECK_INT( nflags, 3 );
        eax_to_windows( "gllu", native, 1, back );
        CHECK_MEM( back, win, 28 );
    }
    /* an unsigned long stays positive; a float is copied as is; two array elements */
    {
        uint8_t win[16], native[32], back[16];
        uint32_t w[4] = { 0xffffffffu, 7, 0x80000000u, 9 };
        uint64_t n[4];

        memcpy( win, w, 16 );
        eax_to_native( "ul", win, 2, native );
        memcpy( n, native, 32 );
        CHECK( n[0] == 0xffffffffull && n[1] == 7 && n[2] == 0x80000000ull && (int64_t)n[3] == 9 );
        eax_to_windows( "ul", native, 2, back );
        CHECK_MEM( back, win, 16 );
    }
    return test_report( "test_eax_abi" );
}
