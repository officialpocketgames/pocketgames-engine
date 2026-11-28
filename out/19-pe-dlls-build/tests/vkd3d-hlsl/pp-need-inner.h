// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
// Spec 19 A27: the nested include: D, and C's default unless a macro passed it
#define D 0
#ifndef C
#define C D
#endif
