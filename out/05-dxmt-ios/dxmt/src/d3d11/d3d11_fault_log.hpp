// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05, the build 109 regression (after items 95 and 96): three 64-bit games died right after
// their second device was made,
// with a write to an address inside the game's own module from code at one fixed place in
// d3d11.dll (d3d11.dll+0x15000, called from d3d11.dll+0x265BE8). The game's own crash handler
// catches the fault first and names no function. So DXMT reports a fault in its own code itself:
// a vectored handler (d3d11_fault_log.cpp) sees an access violation before any frame handler, and
// for the first kMaxReports whose pc is inside DXMT's modules writes
//   dxmt: fault: access violation in d3d11.dll+0x15000 (thread 00b8): write at 0x7ffd393cfa (UnityPlayer.dll+0x583cfa)
//   dxmt: fault: code d3d11.dll+0x14fe0: <32 bytes> | <32 bytes from the pc>
//   dxmt: fault: rax 0x... rbx 0x... (every integer register)
//   dxmt: fault: stack rsp+0x00 0x... (<module>+<offset>), 24 slots
// and then lets the exception go on, so nothing else changes. With the instruction bytes and the
// registers the faulting instruction and the bad pointer's source can be read off the build.
//
// The lines here are pure, for tests/test_fault_log.cpp.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace dxmt::faultlog {

constexpr unsigned kMaxReports = 3;
constexpr size_t kCodeBefore = 32;
constexpr size_t kCodeAfter = 32;
constexpr size_t kStackSlots = 24;

inline std::string
Hex(uint64_t value) {
  char text[24];
  std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
  return text;
}

/* "d3d11.dll+0x15000"; the bare address when no module holds it (`module` null) */
inline std::string
Where(const char *module, uint64_t address, uint64_t base) {
  if (!module || address < base)
    return Hex(address);
  return std::string(module) + "+" + Hex(address - base);
}

/* ExceptionInformation[0] of an access violation */
inline const char *
AccessKind(uint64_t kind) {
  switch (kind) {
  case 0: return "read";
  case 1: return "write";
  case 8: return "execute";
  default: return "access";
  }
}

/* "access violation in d3d11.dll+0x15000 (thread 00b8): write at 0x7ffd393cfa (UnityPlayer.dll+0x583cfa)";
   `address_where` empty when the address is in no module */
inline std::string
HeadLine(const std::string &pc_where, uint32_t thread, uint64_t kind, uint64_t address,
         const std::string &address_where) {
  char tid[16];
  std::snprintf(tid, sizeof(tid), "%04x", thread);
  std::string line = "dxmt: fault: access violation in " + pc_where + " (thread " + tid + "): " + AccessKind(kind) +
                     " at " + Hex(address);
  if (!address_where.empty() && address_where != Hex(address))
    line += " (" + address_where + ")";
  return line;
}

/* "code d3d11.dll+0x14fe0: 48 89 5c 24 08 | 48 89 0a c3"; the bar stands before the byte at
   `pc_index` (bytes before the pc that couldn't be read are left out by the caller) */
inline std::string
CodeLine(const std::string &start_where, const uint8_t *bytes, size_t count, size_t pc_index) {
  std::string line = "dxmt: fault: code " + start_where + ":";
  for (size_t i = 0; i < count; i++) {
    if (i == pc_index)
      line += " |";
    char text[8];
    std::snprintf(text, sizeof(text), " %02x", bytes[i]);
    line += text;
  }
  if (pc_index >= count)
    line += " |";
  return line;
}

/* "rax 0x0000000000000000 rbx ..." (16 hex digits, or 8 for a 32-bit build's registers) */
inline std::string
RegistersLine(const char *const names[], const uint64_t values[], size_t count, bool wide) {
  std::string line = "dxmt: fault:";
  for (size_t i = 0; i < count; i++) {
    char text[48];
    if (wide)
      std::snprintf(text, sizeof(text), " %s 0x%016llx", names[i], static_cast<unsigned long long>(values[i]));
    else
      std::snprintf(text, sizeof(text), " %s 0x%08llx", names[i], static_cast<unsigned long long>(values[i]));
    line += text;
  }
  return line;
}

/* "stack rsp+0x08 0x0000007ffd24c83a (UnityPlayer.dll+0x43c83a)"; `where` empty: no module */
inline std::string
StackLine(const char *sp_name, size_t offset, uint64_t value, const std::string &where, bool wide) {
  char text[64];
  if (wide)
    std::snprintf(text, sizeof(text), "dxmt: fault: stack %s+0x%02zx 0x%016llx", sp_name, offset,
                  static_cast<unsigned long long>(value));
  else
    std::snprintf(text, sizeof(text), "dxmt: fault: stack %s+0x%02zx 0x%08llx", sp_name, offset,
                  static_cast<unsigned long long>(value));
  std::string line = text;
  if (!where.empty())
    line += " (" + where + ")";
  return line;
}

/* d3d11_fault_log.cpp (PE builds): the handler, installed once with the first device (with one
   line saying where this build's functions are), removed when d3d11.dll goes */
void Install();
void Remove();

} // namespace dxmt::faultlog
