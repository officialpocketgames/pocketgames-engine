// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05, the build 109 regression: the self-test of check-arm64ec-thunks.sh. Compiled for
// arm64ec, this shows which by-value returns give a thunk a name that plain functions share.
// With clang 22.1.4 (llvm-mingw 20260421), every e_* function's entry thunk below is named
// $ientry_thunk$cdecl$<return>$i8i8i8i8, where <return> is:
//   e_nontrivial8, e_comlike   i8: an 8-byte class with a destructor or copy constructor is
//                                  returned through a hidden pointer, but named as an integer;
//   e_pod8, e_plain            i8: returned in rax / x0, a plain body;
//   e_unique                   m8;
//   e_pod16, e_nontrivial16    m16;
//   e_string                   m24.
// e_nontrivial8 comes first, so the i8 name gets its struct-return body and e_pod8 and
// e_plain (and, in a DLL, every other function with that name) get it too. The x_* calls show
// the same for exit thunks ($iexit_thunk$cdecl$i8$i8i8). The check requires the scanner to
// report the hazard here: if a toolchain stops showing it, the probe says so.
#include <memory>
#include <string>

struct NonTrivial8 { void *p; ~NonTrivial8(); };
struct Pod8 { void *p; };
struct Pod16 { void *p, *q; };
struct NonTrivial16 { void *p, *q; ~NonTrivial16(); };
template <typename T> struct ComLike {
  T *p = nullptr;
  ComLike() = default;
  ComLike(const ComLike &o) : p(o.p) {}
  ~ComLike() {}
};
struct Iface { virtual ~Iface(); };

NonTrivial8 e_nontrivial8(void *, void *, int, unsigned) { return {}; }
Pod8 e_pod8(void *, void *, int, unsigned) { return {}; }
Pod16 e_pod16(void *, void *, int, unsigned) { return {}; }
NonTrivial16 e_nontrivial16(void *, void *, int, unsigned) { return {}; }
ComLike<Iface> e_comlike(void *, void *, int, unsigned) { return {}; }
std::unique_ptr<int> e_unique(void *, void *, int, unsigned) { return {}; }
std::string e_string(void *, void *, int, unsigned) { return {}; }
long long e_plain(void *, void *, int, unsigned) { return 0; }

NonTrivial8 x_nontrivial8(void *, int);
Pod8 x_pod8(void *, int);
ComLike<Iface> x_comlike(void *, int);
std::unique_ptr<int> x_unique(void *, int);
long long x_plain(void *, int);

void use(void *a) {
  x_nontrivial8(a, 1);
  x_pod8(a, 1);
  x_comlike(a, 1);
  x_unique(a, 1);
  x_plain(a, 1);
}
