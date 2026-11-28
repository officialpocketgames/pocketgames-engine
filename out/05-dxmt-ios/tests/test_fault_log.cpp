// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05, the build 109 regression (d3d11/d3d11_fault_log.hpp): the fault report's lines. The
// handler itself (d3d11_fault_log.cpp) is Win32 and runs only on the device.

#include "test_common.hpp"

#include "d3d11_fault_log.hpp"

#include <string>

using namespace dxmt::faultlog;

#define CHECK_STR(a, b)                                                                                                \
  do {                                                                                                                 \
    g_checks++;                                                                                                        \
    const std::string sa_ = (a), sb_ = (b);                                                                            \
    if (sa_ != sb_) {                                                                                                  \
      g_failures++;                                                                                                    \
      std::printf("FAIL %s:%d:\n  got  %s\n  want %s\n", __FILE__, __LINE__, sa_.c_str(), sb_.c_str());               \
    }                                                                                                                  \
  } while (0)

int
main() {
  CHECK_STR(Hex(0x15000), "0x15000");
  CHECK_STR(Where("d3d11.dll", 0x71E6C25000ull, 0x71E6C10000ull), "d3d11.dll+0x15000");
  CHECK_STR(Where(nullptr, 0x7ffd393cfaull, 0), "0x7ffd393cfa");
  CHECK_STR(Where("x.dll", 0x10, 0x20), "0x10"); // below the base: the address alone

  CHECK_STR(AccessKind(0), "read");
  CHECK_STR(AccessKind(1), "write");
  CHECK_STR(AccessKind(8), "execute");
  CHECK_STR(AccessKind(5), "access");

  CHECK_STR(HeadLine("d3d11.dll+0x15000", 0xb8, 1, 0x7ffd393cfaull, "UnityPlayer.dll+0x583cfa"),
            "dxmt: fault: access violation in d3d11.dll+0x15000 (thread 00b8): write at 0x7ffd393cfa "
            "(UnityPlayer.dll+0x583cfa)");
  CHECK_STR(HeadLine("dxgi.dll+0x2040", 0x24, 0, 0x10, ""),
            "dxmt: fault: access violation in dxgi.dll+0x2040 (thread 0024): read at 0x10");

  const uint8_t code[] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x0a, 0xc3};
  CHECK_STR(CodeLine("d3d11.dll+0x14ffb", code, sizeof(code), 5),
            "dxmt: fault: code d3d11.dll+0x14ffb: 48 89 5c 24 08 | 48 89 0a c3");
  CHECK_STR(CodeLine("d3d11.dll+0x15000", code, 2, 0), "dxmt: fault: code d3d11.dll+0x15000: | 48 89");
  CHECK_STR(CodeLine("d3d11.dll+0x14ffe", code, 2, 2), "dxmt: fault: code d3d11.dll+0x14ffe: 48 89 |"); // pc unreadable

  const char *const names[] = {"rax", "rcx"};
  const uint64_t values[] = {0, 0x7ffd393cfaull};
  CHECK_STR(RegistersLine(names, values, 2, true), "dxmt: fault: rax 0x0000000000000000 rcx 0x0000007ffd393cfa");
  const char *const names32[] = {"eax"};
  const uint64_t values32[] = {0x1234};
  CHECK_STR(RegistersLine(names32, values32, 1, false), "dxmt: fault: eax 0x00001234");

  CHECK_STR(StackLine("rsp", 8, 0x7ffd24c83aull, "UnityPlayer.dll+0x43c83a", true),
            "dxmt: fault: stack rsp+0x08 0x0000007ffd24c83a (UnityPlayer.dll+0x43c83a)");
  CHECK_STR(StackLine("esp", 0x10, 0x5, "", false), "dxmt: fault: stack esp+0x10 0x00000005");
  CHECK(kMaxReports == 3 && kStackSlots == 24 && kCodeBefore == 32 && kCodeAfter == 32);

  std::printf("test_fault_log: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
