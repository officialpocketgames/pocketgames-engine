// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 6 item 12: EAX property layouts, Windows and iOS (eax_abi.h). The GUID values,
// property ids and field types are those of OpenAL Soft 1.24.3 (al/eax/api.h, api.cpp; read in
// refs/openal-soft-1.24.3, the library we build): facts of the EAX API, written here as data.

#include <string.h>

#include "eax_abi.h"

struct guid_value { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; };

static int guid_is( const uint8_t *g, const struct guid_value *v )
{
    uint32_t d1 = (uint32_t)g[0] | (uint32_t)g[1] << 8 | (uint32_t)g[2] << 16 | (uint32_t)g[3] << 24;
    uint16_t d2 = (uint16_t)(g[4] | g[5] << 8), d3 = (uint16_t)(g[6] | g[7] << 8);

    return d1 == v->d1 && d2 == v->d2 && d3 == v->d3 && !memcmp( g + 8, v->d4, 8 );
}

static const struct { struct guid_value guid; struct eax_set set; } sets[] =
{
    { { 0x4A4E6FC1, 0xC341, 0x11D1, { 0xB7, 0x3A, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } },
      { EAXK_LISTENER, 1, 0, "DSPROPSETID_EAX_ReverbProperties" } },
    { { 0x4A4E6FC0, 0xC341, 0x11D1, { 0xB7, 0x3A, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } },
      { EAXK_SOURCE, 1, 0, "DSPROPSETID_EAXBUFFER_ReverbProperties" } },
    { { 0x0306A6A8, 0xB224, 0x11D2, { 0x99, 0xE5, 0x00, 0x00, 0xE8, 0xD8, 0xC7, 0x22 } },
      { EAXK_LISTENER, 2, 0, "DSPROPSETID_EAX20_ListenerProperties" } },
    { { 0x0306A6A7, 0xB224, 0x11D2, { 0x99, 0xE5, 0x00, 0x00, 0xE8, 0xD8, 0xC7, 0x22 } },
      { EAXK_SOURCE, 2, 0, "DSPROPSETID_EAX20_BufferProperties" } },
    { { 0xA8FA6882, 0xB476, 0x11D3, { 0xBD, 0xB9, 0x00, 0xC0, 0xF0, 0x2D, 0xDF, 0x87 } },
      { EAXK_LISTENER, 3, 0, "DSPROPSETID_EAX30_ListenerProperties" } },
    { { 0xA8FA6881, 0xB476, 0x11D3, { 0xBD, 0xB9, 0x00, 0xC0, 0xF0, 0x2D, 0xDF, 0x87 } },
      { EAXK_SOURCE, 3, 0, "DSPROPSETID_EAX30_BufferProperties" } },
    { { 0x1D4870AD, 0x0DEF, 0x43C0, { 0xA4, 0x0C, 0x52, 0x36, 0x32, 0x29, 0x63, 0x42 } },
      { EAXK_CONTEXT, 4, 0, "EAXPROPERTYID_EAX40_Context" } },
    { { 0x57E13437, 0xB932, 0x4AB2, { 0xB8, 0xBD, 0x52, 0x66, 0xC1, 0xA8, 0x87, 0xEE } },
      { EAXK_CONTEXT, 5, 0, "EAXPROPERTYID_EAX50_Context" } },
    { { 0xC4D79F1E, 0xF1AC, 0x436B, { 0xA8, 0x1D, 0xA7, 0x38, 0xE7, 0x04, 0x54, 0x69 } },
      { EAXK_FXSLOT, 4, 0, "EAXPROPERTYID_EAX40_FXSlot0" } },
    { { 0x91F9590F, 0xC388, 0x407A, { 0x84, 0xB0, 0x1B, 0xAE, 0x0E, 0xF7, 0x1A, 0xBC } },
      { EAXK_FXSLOT, 5, 0, "EAXPROPERTYID_EAX50_FXSlot0" } },
    { { 0x08C00E96, 0x74BE, 0x4491, { 0x93, 0xAA, 0xE8, 0xAD, 0x35, 0xA4, 0x91, 0x17 } },
      { EAXK_FXSLOT, 4, 1, "EAXPROPERTYID_EAX40_FXSlot1" } },
    { { 0x8F5F7ACA, 0x9608, 0x4965, { 0x81, 0x37, 0x82, 0x13, 0xC7, 0xB9, 0xD9, 0xDE } },
      { EAXK_FXSLOT, 5, 1, "EAXPROPERTYID_EAX50_FXSlot1" } },
    { { 0x1D433B88, 0xF0F6, 0x4637, { 0x91, 0x9F, 0x60, 0xE7, 0xE0, 0x6B, 0x5E, 0xDD } },
      { EAXK_FXSLOT, 4, 2, "EAXPROPERTYID_EAX40_FXSlot2" } },
    { { 0x3C0F5252, 0x9834, 0x46F0, { 0xA1, 0xD8, 0x5B, 0x95, 0xC4, 0xA0, 0x0A, 0x30 } },
      { EAXK_FXSLOT, 5, 2, "EAXPROPERTYID_EAX50_FXSlot2" } },
    { { 0xEFFF08EA, 0xC7D8, 0x44AB, { 0x93, 0xAD, 0x6D, 0xBD, 0x5F, 0x91, 0x00, 0x64 } },
      { EAXK_FXSLOT, 4, 3, "EAXPROPERTYID_EAX40_FXSlot3" } },
    { { 0xE2EB0EAA, 0xE806, 0x45E7, { 0x9F, 0x86, 0x06, 0xC1, 0x57, 0x1A, 0x6F, 0xA3 } },
      { EAXK_FXSLOT, 5, 3, "EAXPROPERTYID_EAX50_FXSlot3" } },
    { { 0x1B86B823, 0x22DF, 0x4EAE, { 0x8B, 0x3C, 0x12, 0x78, 0xCE, 0x54, 0x42, 0x27 } },
      { EAXK_SOURCE, 4, 0, "EAXPROPERTYID_EAX40_Source" } },
    { { 0x5EDF82F0, 0x24A7, 0x4F38, { 0x8E, 0x64, 0x2F, 0x09, 0xCA, 0x05, 0xDE, 0xE1 } },
      { EAXK_SOURCE, 5, 0, "EAXPROPERTYID_EAX50_Source" } },
};

/* the effects and their property structures (field order = property id - 2) */
#define L_REVERB "ufflllffflfvlfvffffffffu"   /* EAXREVERBPROPERTIES */
static const struct { struct guid_value guid; const char *name; const char *layout; } effects[] =
{
    { { 0x0CF95C8F, 0xA3CC, 0x4849, { 0xB0, 0xB6, 0x83, 0x2E, 0xCC, 0x18, 0x22, 0xDF } }, "EAX_REVERB_EFFECT", L_REVERB },
    { { 0xBFB7A01E, 0x7825, 0x4039, { 0x92, 0x7F, 0x03, 0xAA, 0xBD, 0xA0, 0xC5, 0x60 } }, "EAX_AGCCOMPRESSOR_EFFECT", "u" },
    { { 0xEC3130C0, 0xAC7A, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_AUTOWAH_EFFECT", "ffll" },
    { { 0xDE6D6FE0, 0xAC79, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_CHORUS_EFFECT", "ulffff" },
    { { 0x975A4CE0, 0xAC7E, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_DISTORTION_EFFECT", "flfff" },
    { { 0x0E9F1BC0, 0xAC82, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_ECHO_EFFECT", "fffff" },
    { { 0x65F94CE0, 0x9793, 0x11D3, { 0x93, 0x9D, 0x00, 0xC0, 0xF0, 0x2D, 0xD6, 0xF0 } }, "EAX_EQUALIZER_EFFECT", "lflfflfflf" },
    { { 0xA70007C0, 0x07D2, 0x11D3, { 0x9B, 0x1E, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_FLANGER_EFFECT", "ulffff" },
    { { 0xDC3E1880, 0x9212, 0x11D3, { 0x93, 0x9D, 0x00, 0xC0, 0xF0, 0x2D, 0xD6, 0xF0 } }, "EAX_FREQUENCYSHIFTER_EFFECT", "fuu" },
    { { 0xE41CF10C, 0x3383, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_VOCALMORPHER_EFFECT", "ululuf" },
    { { 0xE7905100, 0xAFB2, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_PITCHSHIFTER_EFFECT", "ll" },
    { { 0x0B89FE60, 0xAFB5, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } }, "EAX_RINGMODULATOR_EFFECT", "ffu" },
};

struct eax_set eax_classify( const uint8_t guid[16] )
{
    static const struct eax_set unknown = { EAXK_UNKNOWN, 0, 0, NULL };
    unsigned int i;

    if (guid)
        for (i = 0; i < sizeof(sets) / sizeof(sets[0]); i++)
            if (guid_is( guid, &sets[i].guid )) return sets[i].set;
    return unknown;
}

static int effect_index( const uint8_t *guid )
{
    unsigned int i;

    if (guid)
        for (i = 0; i < sizeof(effects) / sizeof(effects[0]); i++)
            if (guid_is( guid, &effects[i].guid )) return (int)i;
    return -1;
}

const char *eax_effect_name( const uint8_t guid[16] )
{
    int i = effect_index( guid );
    return i < 0 ? NULL : effects[i].name;
}

/* field `index` of a structure layout as a one-field layout (a static string per char) */
static const char *field( const char *layout, uint32_t index )
{
    static const char one[][2] = { "l", "u", "f", "g", "v" };
    const char *p;

    if (index >= strlen( layout )) return NULL;
    p = strchr( "lufgv", layout[index] );
    return p ? one[p - "lufgv"] : NULL;
}

/* a whole structure (ALLPARAMETERS = 1) or one of its fields (ids from `first` on) */
static const char *struct_or_field( const char *layout, uint32_t id, uint32_t first )
{
    if (id == 1) return layout;
    if (id < first) return NULL;
    return field( layout, id - first );
}

#define L_EAX30SOURCE "lllllflffflflffffu"     /* EAX30SOURCEPROPERTIES */
#define L_EAX2BUFFER "llllflflfflfu"           /* EAX20BUFFERPROPERTIES */
#define L_EAX2LISTENER "llffflflfufffu"        /* EAX20LISTENERPROPERTIES */

const char *eax_layout( const struct eax_set *set, uint32_t property, const uint8_t *effect, int *array )
{
    uint32_t id = property & ~EAX_DEFERRED;
    int e;

    *array = 0;
    switch (set->kind)
    {
    case EAXK_CONTEXT:
        switch (id)
        {
        case 1: return set->version >= 5 ? "gffff" : "gfff";   /* EAX40/50CONTEXTPROPERTIES */
        case 2: return "g";
        case 3: case 4: case 5: case 9: return "f";
        case 6: return "l";                                   /* LASTERROR */
        case 7: return "u";                                   /* SPEAKERCONFIG */
        case 8: return "uu";                                  /* EAXSESSIONPROPERTIES */
        }
        return NULL;
    case EAXK_FXSLOT:
        if (id >= EAX_FXSLOT_NONE)
        {
            switch (id - EAX_FXSLOT_NONE)
            {
            case 1: return set->version >= 5 ? "gllulf" : "gllu";   /* EAX40/50FXSLOTPROPERTIES */
            case 2: return "g";
            case 3: case 4: case 6: return "l";
            case 5: return "u";
            case 7: return "f";
            }
            return NULL;
        }
        if ((e = effect_index( effect )) < 0) return NULL;   /* the slot's effect: not known */
        return struct_or_field( effects[e].layout, id, 2 );
    case EAXK_LISTENER:
        if (set->version == 1) return id == 0 ? "ufff" : id == 1 ? "u" : id <= 4 ? "f" : NULL;
        if (set->version == 2) return struct_or_field( L_EAX2LISTENER, id, 2 );
        return struct_or_field( L_REVERB, id, 2 );
    case EAXK_SOURCE:
        if (set->version == 1) return id <= 1 ? "f" : NULL;
        if (set->version == 2) return struct_or_field( L_EAX2BUFFER, id, 2 );
        switch (id)
        {
        case 0: return NULL;
        case 1: return set->version >= 5 ? L_EAX30SOURCE "f" : L_EAX30SOURCE;
        case 2: return "lf";                                  /* EAXOBSTRUCTIONPROPERTIES */
        case 3: return "lfff";                                /* EAXOCCLUSIONPROPERTIES */
        case 4: return "lf";                                  /* EAXEXCLUSIONPROPERTIES */
        }
        if (id <= 22) return field( L_EAX30SOURCE, id - 5 );
        if (set->version < 4) return NULL;
        *array = 1;
        switch (id)
        {
        case 23: return "gll";                                /* EAXSOURCESENDPROPERTIES */
        case 24: return "glllffflf";                          /* EAXSOURCEALLSENDPROPERTIES */
        case 25: return "glfff";                              /* EAXSOURCEOCCLUSIONSENDPROPERTIES */
        case 26: return "glf";                                /* EAXSOURCEEXCLUSIONSENDPROPERTIES */
        case 27: return "g";                                  /* active FX slot ids */
        }
        *array = 0;
        if (set->version < 5) return NULL;
        switch (id)
        {
        case 28: return "f";                                  /* MACROFXFACTOR */
        case 29: *array = 1; return "ll";                     /* EAXSPEAKERLEVELPROPERTIES */
        case 30: return "llllu";                              /* EAXSOURCE2DPROPERTIES */
        }
        return NULL;
    default:
        return NULL;
    }
}

static size_t field_size( char c, int lp64 )
{
    switch (c)
    {
    case 'l': case 'u': return lp64 ? 8 : 4;
    case 'g': return 16;
    case 'v': return 12;
    default: return 4;
    }
}

static size_t field_align( char c, int lp64 ) { return (c == 'l' || c == 'u') && lp64 ? 8 : 4; }

size_t eax_layout_size( const char *layout, int lp64 )
{
    size_t off = 0, align = 4, a;
    const char *p;

    for (p = layout; *p; p++)
    {
        a = field_align( *p, lp64 );
        if (a > align) align = a;
        off = (off + a - 1) & ~(a - 1);
        off += field_size( *p, lp64 );
    }
    return (off + align - 1) & ~(align - 1);
}

int eax_layout_differs( const char *layout )
{
    return layout && strpbrk( layout, "lu" ) != NULL;
}

static void convert( const char *layout, const uint8_t *src, int src_lp64, size_t count, uint8_t *dst )
{
    size_t src_size = eax_layout_size( layout, src_lp64 ), dst_size = eax_layout_size( layout, !src_lp64 );
    size_t i;

    memset( dst, 0, count * dst_size );
    for (i = 0; i < count; i++)
    {
        const uint8_t *s = src + i * src_size;
        uint8_t *d = dst + i * dst_size;
        size_t so = 0, doff = 0, n;
        const char *p;

        for (p = layout; *p; p++)
        {
            so = (so + field_align( *p, src_lp64 ) - 1) & ~(field_align( *p, src_lp64 ) - 1);
            doff = (doff + field_align( *p, !src_lp64 ) - 1) & ~(field_align( *p, !src_lp64 ) - 1);
            if (*p == 'l' || *p == 'u')
            {
                if (src_lp64)
                {
                    int64_t v;
                    uint32_t w;
                    memcpy( &v, s + so, 8 );
                    w = (uint32_t)v;
                    memcpy( d + doff, &w, 4 );
                }
                else
                {
                    uint32_t w;
                    uint64_t v;
                    memcpy( &w, s + so, 4 );
                    v = *p == 'l' ? (uint64_t)(int64_t)(int32_t)w : (uint64_t)w;
                    memcpy( d + doff, &v, 8 );
                }
            }
            else
            {
                n = field_size( *p, 0 );
                memcpy( d + doff, s + so, n );
            }
            so += field_size( *p, src_lp64 );
            doff += field_size( *p, !src_lp64 );
        }
    }
}

void eax_to_native( const char *layout, const uint8_t *win, size_t count, uint8_t *native )
{
    convert( layout, win, 0, count, native );
}

void eax_to_windows( const char *layout, const uint8_t *native, size_t count, uint8_t *win )
{
    convert( layout, native, 1, count, win );
}
