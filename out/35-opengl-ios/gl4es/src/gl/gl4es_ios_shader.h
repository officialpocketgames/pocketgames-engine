// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 35 item 17: 1D textures in GLSL. gl4es stores a 1D texture as a 2D texture one texel
// high; GLSL ES 1.00 has no sampler1D and no texture1D functions, so the shader converter
// (shaderconv.c) rewrites them onto that 2D texture, and a program's link (program.c) marks the
// samplers its sources declared sampler1D, so a draw binds the unit's 1D texture (fpe.c). New in
// this tree's gl4es; pure string work on gl4es's string_utils.c, tested on the host.

#ifndef GL4ES_IOS_SHADER_H
#define GL4ES_IOS_SHADER_H

/* What gl4es_ios_rewrite_1d left as it is (GLSL ES 1.00 has nothing to put them on) */
#define GL4ES_IOS_1D_SHADOW 0x1u   /* sampler1DShadow and shadow1D, shadow1DProj, shadow1DLod, ... */
#define GL4ES_IOS_1D_ARRAY  0x2u   /* sampler1DArray(Shadow) and texture1DArray, shadow1DArray, ... */
#define GL4ES_IOS_1D_GRAD   0x4u   /* texture1DGradARB, texture1DProjGradARB (ARB_shader_texture_lod) */

/* the once-per-app gate's key (gl4es_ios_first_time, gl4es_ios_pixels.h) for the line naming
 * what was left: GL4ES_IOS_ONCE_1D | the bit */
#define GL4ES_IOS_ONCE_1D   0x02000000u

/* Rewrites the shader text src (gl4es's buffer of *size bytes, which may move: the result is
 * the buffer to use):
 * - the type sampler1D becomes sampler2D (sampler1DShadow and sampler1DArray stay as they are);
 * - texture1D, texture1DProj, texture1DLod and texture1DProjLod become _gl4es_texture1D, ... ,
 *   helpers that sample the 2D texture's one row at its middle (t = 0.5); a projective form
 *   divides by its last component, as GLSL 1.20 says. The Lod helpers call texture2DLod and
 *   texture2DProjLod, which the converter's next step handles as for any program. A fragment
 *   shader also gets the forms with a bias.
 * The helpers used go in at line `headline` (gl4es_getline). *left receives the
 * GL4ES_IOS_1D_* of the 1D names found that are left as they are (0: none). Whole words only, as
 * all of the converter's replacements. */
char *gl4es_ios_rewrite_1d( char *src, int *size, int headline, int is_vertex, unsigned int *left );

/* 1 when the GLSL source declares name with the type sampler1D (a uniform, alone or in a list,
 * an array or not), else 0. name may end in "[...]", which is ignored. */
int gl4es_ios_declares_sampler1d( const char *source, const char *name );

/* The name of a GL4ES_IOS_1D_* bit, for the log line ("sampler1DShadow", ...). */
const char *gl4es_ios_1d_left_name( unsigned int bit );

#endif
