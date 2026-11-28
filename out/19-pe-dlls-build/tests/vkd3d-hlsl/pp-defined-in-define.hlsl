// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
// Spec 19 A27: the operands come from passed macros (A, B, C, E) and from a nested guarded include
// (D, and C's default); NEED is object-like (a space before "("), and the #define just before
// "#if NEED " (trailing space) has "defined(" in its body. NEED is 1, so the struct has its member
// "pixel" and this compiles; vkd3d 1.19 took #else (E5005 'Field "pixel" is not defined').
#include "pp-need-outer.h"
#ifndef B
#define B 0
#endif
#if A
#define NEED (A || B || C != D || E) 
#define L (L1 || L2)
#define G (defined(X) && G2)
struct S
{
#if NEED 
    float4 pixel : TEXCOORD0;
#else
    float4 other : TEXCOORD0;
#endif
};
#endif

float4 main(S s) : SV_Target
{
    return s.pixel;
}
