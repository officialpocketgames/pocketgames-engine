// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
// Spec 19 A27, preprocessed only: each "int <name>;" left in the output is a branch taken.
// Expected: a_taken, f_function_like, e_taken, after_define_taken, x_defined_taken,
// y_undefined_else, elif_taken; never y_wrong or wrong1.
#define A 1
#define B 0
#define C 2
#define D 0
#define E 0

// (a) a space before "(": object-like
#define NEED_A (A || B || C != D || E)
#if NEED_A
int a_taken;
#endif

// no space: function-like
#define F(x) (x)
#if F(1) && !F(0)
int f_function_like;
#endif

// (e) the expression itself
#if A || B || C != D || E
int e_taken;
#endif

// "defined" in a #define body is text until an #if expands the macro
#define X_DEFINED (defined(A) && A)
#define Y_UNDEFINED (defined(NOT_THERE) || 0)
#if NEED_A
int after_define_taken;
#endif
#if X_DEFINED
int x_defined_taken;
#endif
#if Y_UNDEFINED
int y_wrong;
#else
int y_undefined_else;
#endif

// "defined" in #if and #elif
#if defined(NOT_THERE)
int wrong1;
#elif defined A && NEED_A
int elif_taken;
#endif
