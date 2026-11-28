// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 35 item 16, host tests only (test_pgl_core.c): stands in for ANGLE's EGL/eglext_angle.h,
// which this folder doesn't have, so pgl_core.c compiles on Linux against gl4es's copies of the
// Khronos EGL and GLES 2 headers. It defines only the three names pgl_core.c uses, with values
// of its own: the test's fake EGL never reads them. The iOS build uses ANGLE's header.

#ifndef PGL_TEST_EGLEXT_ANGLE_H
#define PGL_TEST_EGLEXT_ANGLE_H

#define EGL_PLATFORM_ANGLE_ANGLE            0x7E01
#define EGL_PLATFORM_ANGLE_TYPE_ANGLE       0x7E02
#define EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE 0x7E03

#endif
