// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 35 item 17, on the host: gl4es/src/gl/gl4es_ios_shader.c with gl4es's string_utils.c (the
// object check-gl4es.sh compiled): the sampler1D / texture1D rewrite and the sampler1D
// declaration scan a program's link uses.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gl4es_ios_shader.h"
#include "string_utils.h"

static int checks, failures;

#define CHECK( cond, ... ) \
    do { \
        checks++; \
        if (!(cond)) \
        { \
            failures++; \
            printf( "FAIL %s:%d: ", __FILE__, __LINE__ ); \
            printf( __VA_ARGS__ ); \
            printf( "\n" ); \
        } \
    } while (0)

/* gl4es's buffers: allocated, with their size, growing as the converter's do */
static char *rewrite( const char *src, int headline, int is_vertex, unsigned int *left )
{
    int size = (int)strlen( src ) + 1;
    char *buf = malloc( size );

    memcpy( buf, src, size );
    return gl4es_ios_rewrite_1d( buf, &size, headline, is_vertex, left );
}

static int has( const char *text, const char *what )
{
    return strstr( text, what ) != NULL;
}

/* whole words, as the converter counts them */
static int has_word( const char *text, const char *word )
{
    return gl4es_find_string( text, word ) != NULL;
}

static int count( const char *text, const char *what )
{
    int n = 0;
    for (const char *p = text; (p = strstr( p, what )); p += strlen( what )) n++;
    return n;
}

static void test_fragment( void )
{
    static const char src[] =
        "precision mediump float;\n"
        "uniform sampler1D pal;\n"
        "uniform sampler2D img;\n"
        "varying vec4 tc;\n"
        "void main() {\n"
        " float i = texture2D(img, tc.xy).r;\n"
        " gl_FragColor = texture1D(pal, i) + texture1D(pal, i, 1.0) + texture1DProj(pal, tc.xw)\n"
        "  + texture1DProj (pal, tc);\n"
        "}\n";
    unsigned int left = 1234;
    char *out = rewrite( src, 1, 0, &left );

    CHECK( left == 0, "left %#x", left );
    CHECK( !has_word( out, "sampler1D" ), "sampler1D still there:\n%s", out );
    CHECK( has( out, "uniform sampler2D pal;\n" ), "pal not a sampler2D:\n%s", out );
    CHECK( has( out, "uniform sampler2D img;\n" ), "img changed" );
    CHECK( has( out, "_gl4es_texture1D(pal, i) + _gl4es_texture1D(pal, i, 1.0) + _gl4es_texture1DProj(pal, tc.xw)" ),
           "the calls:\n%s", out );
    CHECK( has( out, "_gl4es_texture1DProj (pal, tc);" ), "a call with a space before its '('" );
    CHECK( !has_word( out, "texture1D" ) && !has_word( out, "texture1DProj" ), "a 1D call left:\n%s", out );
    CHECK( has( out, "texture2D(img, tc.xy)" ), "the 2D call changed" );
    /* the helpers: after line 1 (the precision), before the declarations */
    CHECK( !strncmp( out, "precision mediump float;\nvec4 _gl4es_texture1D", strlen( "precision mediump float;\nvec4 _gl4es_texture1D" ) ),
           "helpers not at line 1:\n%s", out );
    CHECK( has( out, "vec4 _gl4es_texture1D(sampler2D s, float c) {\n return texture2D(s, vec2(c, 0.5));\n}\n" ),
           "texture1D's helper" );
    CHECK( has( out, "vec4 _gl4es_texture1D(sampler2D s, float c, float b) {\n return texture2D(s, vec2(c, 0.5), b);\n}\n" ),
           "texture1D's bias form in a fragment shader" );
    CHECK( has( out, "vec4 _gl4es_texture1DProj(sampler2D s, vec2 c) {\n return texture2DProj(s, vec3(c.x, 0.5 * c.y, c.y));\n}\n" ),
           "texture1DProj(vec2)'s helper" );
    CHECK( has( out, "vec4 _gl4es_texture1DProj(sampler2D s, vec4 c) {\n return texture2DProj(s, vec3(c.x, 0.5 * c.w, c.w));\n}\n" ),
           "texture1DProj(vec4)'s helper" );
    CHECK( count( out, "vec4 _gl4es_texture1DProj(" ) == 4, "texture1DProj's four forms" );
    CHECK( !has( out, "_gl4es_texture1DLod" ), "an unused Lod helper" );
    CHECK( has( out, "uniform sampler2D pal;\nuniform sampler2D img;\nvarying vec4 tc;\nvoid main() {\n" ), "the rest moved" );
    free( out );
}

static void test_vertex( void )
{
    static const char src[] =
        "uniform sampler1D ramp;\n"
        "attribute vec4 pos;\n"
        "varying vec4 col;\n"
        "void main() {\n"
        " col = texture1DLod(ramp, pos.x, 0.0) + texture1DProjLod(ramp, pos.xy, 0.0) + texture1D(ramp, 0.25);\n"
        " gl_Position = pos;\n"
        "}\n";
    unsigned int left = 1234;
    char *out = rewrite( src, 0, 1, &left );

    CHECK( left == 0, "left %#x", left );
    CHECK( has( out, "uniform sampler2D ramp;" ), "ramp not a sampler2D" );
    CHECK( has( out, "_gl4es_texture1DLod(ramp, pos.x, 0.0) + _gl4es_texture1DProjLod(ramp, pos.xy, 0.0) + _gl4es_texture1D(ramp, 0.25)" ),
           "the calls:\n%s", out );
    CHECK( has( out, "vec4 _gl4es_texture1DLod(sampler2D s, float c, float l) {\n return texture2DLod(s, vec2(c, 0.5), l);\n}\n" ),
           "texture1DLod's helper" );
    CHECK( has( out, "vec4 _gl4es_texture1DProjLod(sampler2D s, vec2 c, float l) {\n return texture2DProjLod(s, vec3(c.x, 0.5 * c.y, c.y), l);\n}\n" ),
           "texture1DProjLod(vec2)'s helper" );
    CHECK( has( out, "vec4 _gl4es_texture1DProjLod(sampler2D s, vec4 c, float l) {\n return texture2DProjLod(s, vec3(c.x, 0.5 * c.w, c.w), l);\n}\n" ),
           "texture1DProjLod(vec4)'s helper" );
    CHECK( count( out, "vec4 _gl4es_texture1D(" ) == 1, "a vertex shader gets no bias form:\n%s", out );
    CHECK( !has( out, "_gl4es_texture1DProj(" ), "an unused Proj helper" );
    free( out );
}

static void test_left_alone( void )
{
    static const char shadow[] =
        "uniform sampler1DShadow depth;\n"
        "uniform sampler1D pal;\n"
        "void main() { gl_FragColor = shadow1D(depth, vec3(0.5)) + texture1D(pal, 0.5); }\n";
    static const char arrays[] =
        "uniform sampler1DArray layers;\n"
        "void main() { gl_FragColor = texture1DArray(layers, vec2(0.5, 1.0)); }\n";
    static const char grad[] =
        "uniform sampler1D pal;\n"
        "void main() { gl_FragColor = texture1DGradARB(pal, 0.5, 0.0, 0.0); }\n";
    static const char none[] =
        "uniform sampler2D img;\n"
        "uniform float mysampler1D, sampler1Dx;\n"
        "void main() { gl_FragColor = texture2D(img, vec2(mysampler1D, sampler1Dx)); }\n";
    unsigned int left;
    char *out;

    out = rewrite( shadow, 0, 0, &left );
    CHECK( left == GL4ES_IOS_1D_SHADOW, "shadow: left %#x", left );
    CHECK( has( out, "uniform sampler1DShadow depth;" ) && has( out, "shadow1D(depth, vec3(0.5))" ),
           "the shadow sampler changed:\n%s", out );
    CHECK( has( out, "uniform sampler2D pal;" ) && has( out, "_gl4es_texture1D(pal, 0.5)" ), "the plain one beside it" );
    free( out );

    out = rewrite( arrays, 0, 0, &left );
    CHECK( left == GL4ES_IOS_1D_ARRAY, "arrays: left %#x", left );
    CHECK( !strcmp( out, arrays ), "an array sampler changed:\n%s", out );
    free( out );

    out = rewrite( grad, 0, 0, &left );
    CHECK( left == GL4ES_IOS_1D_GRAD, "grad: left %#x", left );
    CHECK( has( out, "uniform sampler2D pal;" ) && has( out, "texture1DGradARB(pal" ), "the Grad call:\n%s", out );
    free( out );

    out = rewrite( none, 2, 0, &left );
    CHECK( left == 0, "none: left %#x", left );
    CHECK( !strcmp( out, none ), "a shader with no 1D changed:\n%s", out );
    free( out );

    CHECK( !strcmp( gl4es_ios_1d_left_name( GL4ES_IOS_1D_SHADOW ), "sampler1DShadow" ), "shadow's name" );
    CHECK( !strcmp( gl4es_ios_1d_left_name( GL4ES_IOS_1D_ARRAY ), "sampler1DArray" ), "array's name" );
    CHECK( !strcmp( gl4es_ios_1d_left_name( GL4ES_IOS_1D_GRAD ), "texture1DGradARB" ), "grad's name" );
    CHECK( !strcmp( gl4es_ios_1d_left_name( 0x80 ), "?" ), "an unknown bit" );
}

static void test_declares( void )
{
    static const char src[] =
        "uniform sampler1D pal;\n"
        "uniform lowp sampler1D a, b[2] ,\n c;\n"
        "uniform sampler1DShadow sh;\n"
        "uniform sampler2D pal1D, img;\n"
        "vec4 f(sampler1D s, float x) { return texture1D(s, x); }\n";

    CHECK( gl4es_ios_declares_sampler1d( src, "pal" ), "pal" );
    CHECK( gl4es_ios_declares_sampler1d( src, "a" ), "a" );
    CHECK( gl4es_ios_declares_sampler1d( src, "b" ), "b" );
    CHECK( gl4es_ios_declares_sampler1d( src, "b[1]" ), "b[1]" );
    CHECK( gl4es_ios_declares_sampler1d( src, "c" ), "c, after a line break" );
    CHECK( gl4es_ios_declares_sampler1d( src, "s" ), "a parameter (harmless: no uniform has its name)" );
    CHECK( !gl4es_ios_declares_sampler1d( src, "sh" ), "a sampler1DShadow" );
    CHECK( !gl4es_ios_declares_sampler1d( src, "pal1D" ), "a sampler2D named pal1D" );
    CHECK( !gl4es_ios_declares_sampler1d( src, "img" ), "img" );
    CHECK( !gl4es_ios_declares_sampler1d( src, "pa" ), "a prefix of a name" );
    CHECK( !gl4es_ios_declares_sampler1d( src, "x" ), "a float parameter" );
    CHECK( !gl4es_ios_declares_sampler1d( NULL, "pal" ), "no source" );
    CHECK( !gl4es_ios_declares_sampler1d( src, "" ), "an empty name" );
    CHECK( !gl4es_ios_declares_sampler1d( "uniform sampler1D", "pal" ), "a declaration cut short" );
    CHECK( !gl4es_ios_declares_sampler1d( "uniform sampler1D p[2", "q" ), "an array cut short" );
}

int main( void )
{
    test_fragment();
    test_vertex();
    test_left_alone();
    test_declares();
    printf( "test_gl4es_ios_shader: %d checks, %d failures\n", checks, failures );
    return failures ? 1 : 0;
}
