// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 35 item 17: 1D textures in GLSL (gl4es_ios_shader.h). New in this tree's gl4es.

#include <string.h>

#include "gl4es_ios_shader.h"
#include "string_utils.h"

/* A texture1D function and its helper: a 1D texture is a 2D texture one texel high, sampled at
 * its row's middle. GLSL 1.20's projective forms divide the coordinate by its last component. */
struct helper
{
    const char *name;     /* the GLSL 1.20 function */
    const char *ios;      /* its helper's name */
    const char *code;     /* the helper */
    const char *bias;     /* the forms with a bias, fragment shaders only (NULL: none) */
};

static const struct helper helpers[] =
{
    {
        "texture1D", "_gl4es_texture1D",
        "vec4 _gl4es_texture1D(sampler2D s, float c) {\n"
        " return texture2D(s, vec2(c, 0.5));\n"
        "}\n",
        "vec4 _gl4es_texture1D(sampler2D s, float c, float b) {\n"
        " return texture2D(s, vec2(c, 0.5), b);\n"
        "}\n",
    },
    {
        "texture1DProj", "_gl4es_texture1DProj",
        "vec4 _gl4es_texture1DProj(sampler2D s, vec2 c) {\n"
        " return texture2DProj(s, vec3(c.x, 0.5 * c.y, c.y));\n"
        "}\n"
        "vec4 _gl4es_texture1DProj(sampler2D s, vec4 c) {\n"
        " return texture2DProj(s, vec3(c.x, 0.5 * c.w, c.w));\n"
        "}\n",
        "vec4 _gl4es_texture1DProj(sampler2D s, vec2 c, float b) {\n"
        " return texture2DProj(s, vec3(c.x, 0.5 * c.y, c.y), b);\n"
        "}\n"
        "vec4 _gl4es_texture1DProj(sampler2D s, vec4 c, float b) {\n"
        " return texture2DProj(s, vec3(c.x, 0.5 * c.w, c.w), b);\n"
        "}\n",
    },
    {
        "texture1DLod", "_gl4es_texture1DLod",
        "vec4 _gl4es_texture1DLod(sampler2D s, float c, float l) {\n"
        " return texture2DLod(s, vec2(c, 0.5), l);\n"
        "}\n",
        NULL,
    },
    {
        "texture1DProjLod", "_gl4es_texture1DProjLod",
        "vec4 _gl4es_texture1DProjLod(sampler2D s, vec2 c, float l) {\n"
        " return texture2DProjLod(s, vec3(c.x, 0.5 * c.y, c.y), l);\n"
        "}\n"
        "vec4 _gl4es_texture1DProjLod(sampler2D s, vec4 c, float l) {\n"
        " return texture2DProjLod(s, vec3(c.x, 0.5 * c.w, c.w), l);\n"
        "}\n",
        NULL,
    },
};

/* the 1D names left as they are, by what they need that GLSL ES 1.00 lacks */
static const struct { const char *name; unsigned int bit; } left_names[] =
{
    { "sampler1DShadow", GL4ES_IOS_1D_SHADOW },
    { "shadow1D", GL4ES_IOS_1D_SHADOW },
    { "shadow1DProj", GL4ES_IOS_1D_SHADOW },
    { "shadow1DLod", GL4ES_IOS_1D_SHADOW },
    { "shadow1DProjLod", GL4ES_IOS_1D_SHADOW },
    { "sampler1DArray", GL4ES_IOS_1D_ARRAY },
    { "sampler1DArrayShadow", GL4ES_IOS_1D_ARRAY },
    { "texture1DArray", GL4ES_IOS_1D_ARRAY },
    { "texture1DArrayLod", GL4ES_IOS_1D_ARRAY },
    { "shadow1DArray", GL4ES_IOS_1D_ARRAY },
    { "shadow1DArrayLod", GL4ES_IOS_1D_ARRAY },
    { "texture1DGradARB", GL4ES_IOS_1D_GRAD },
    { "texture1DProjGradARB", GL4ES_IOS_1D_GRAD },
    { "shadow1DGradARB", GL4ES_IOS_1D_GRAD },
    { "shadow1DProjGradARB", GL4ES_IOS_1D_GRAD },
};

char *gl4es_ios_rewrite_1d( char *src, int *size, int headline, int is_vertex, unsigned int *left )
{
    size_t i;

    *left = 0;
    for (i = 0; i < sizeof(left_names) / sizeof(left_names[0]); i++)
        if (gl4es_find_string( src, left_names[i].name )) *left |= left_names[i].bit;

    if (gl4es_find_string( src, "sampler1D" )) src = gl4es_inplace_replace( src, size, "sampler1D", "sampler2D" );
    for (i = 0; i < sizeof(helpers) / sizeof(helpers[0]); i++)
    {
        if (!gl4es_find_string( src, helpers[i].name )) continue;
        src = gl4es_inplace_replace( src, size, helpers[i].name, helpers[i].ios );
        src = gl4es_inplace_insert( gl4es_getline( src, headline ), helpers[i].code, src, size );
        if (!is_vertex && helpers[i].bias)
            src = gl4es_inplace_insert( gl4es_getline( src, headline ), helpers[i].bias, src, size );
    }
    return src;
}

static int is_ident( char c )
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static const char *skip_space( const char *p )
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

int gl4es_ios_declares_sampler1d( const char *source, const char *name )
{
    size_t len = strcspn( name, "[" );
    const char *p = source, *id;

    if (!source || !len) return 0;
    while ((p = gl4es_find_string( p, "sampler1D" )))
    {
        p += strlen( "sampler1D" );
        /* the declarators: name, name[n], ... up to ';' (or a parameter's ',' or ')') */
        for (;;)
        {
            p = skip_space( p );
            for (id = p; is_ident( *p ); p++) ;
            if (p == id) break;
            if ((size_t)(p - id) == len && !strncmp( id, name, len )) return 1;
            p = skip_space( p );
            if (*p == '[')
            {
                if (!(p = strchr( p, ']' ))) return 0;
                p = skip_space( p + 1 );
            }
            if (*p != ',') break;
            p++;
        }
    }
    return 0;
}

const char *gl4es_ios_1d_left_name( unsigned int bit )
{
    switch (bit)
    {
    case GL4ES_IOS_1D_SHADOW: return "sampler1DShadow";
    case GL4ES_IOS_1D_ARRAY: return "sampler1DArray";
    case GL4ES_IOS_1D_GRAD: return "texture1DGradARB";
    default: return "?";
    }
}
