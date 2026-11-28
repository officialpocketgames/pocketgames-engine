// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05, the build 109 regression: the fault report for DXMT's own code (d3d11_fault_log.hpp).
// A vectored exception handler, installed with the first device and removed when d3d11.dll goes.
// It only reads: the exception record, the context, the code around the pc and the stack. It
// writes through Wine's debug output (ntdll's __wine_dbg_output, as spec 05 B4's failure lines),
// never through the logger, whose lock the faulting thread may hold. Then the search goes on.

#include "d3d11_fault_log.hpp"

#include "d3d11_call_stats.hpp"
#include "d3d11_device_log.hpp"
#include "d3d11_share.hpp"
#include "dxmt_mem_report.hpp"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

/* the registers and the stack are read on x86-64 (not arm64ec) and i386 */
#if (defined(__x86_64__) && !defined(__arm64ec__)) || defined(__i386__)
#define DXMT_FAULT_REGISTERS 1
#endif

namespace dxmt::faultlog {

namespace {

void
Output(const std::string &line) {
  typedef int(__cdecl * PFN_wine_dbg_output)(const char *);
  static PFN_wine_dbg_output output = [] {
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    return ntdll ? reinterpret_cast<PFN_wine_dbg_output>(GetProcAddress(ntdll, "__wine_dbg_output")) : nullptr;
  }();
  const std::string text = line + "\n";
  if (output) {
    output(text.c_str());
  } else {
    fputs(text.c_str(), stderr);
    fflush(stderr);
  }
}

/* The module holding `address` and its file name, without taking a reference. */
HMODULE
ModuleOf(uint64_t address, char (&name)[MAX_PATH]) {
  name[0] = 0;
  HMODULE module = nullptr;
  if (!GetModuleHandleExA(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCSTR>(uintptr_t(address)), &module
      ) ||
      !module)
    return nullptr;
  char path[MAX_PATH];
  DWORD length = GetModuleFileNameA(module, path, DWORD(sizeof(path)));
  if (!length || length >= sizeof(path))
    return module;
  const char *base = path;
  for (const char *p = path; *p; p++) {
    if (*p == '\\' || *p == '/')
      base = p + 1;
  }
  std::snprintf(name, sizeof(name), "%s", base);
  return module;
}

std::string
WhereOf(uint64_t address) {
  char name[MAX_PATH];
  HMODULE module = ModuleOf(address, name);
  if (!module)
    return std::string();
  return Where(name[0] ? name : "?", address, uint64_t(uintptr_t(module)));
}

/* [begin, begin + size) committed and readable */
bool
Readable(uint64_t begin, size_t size) {
  uint64_t at = begin;
  const uint64_t end = begin + size;
  while (at < end) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(reinterpret_cast<const void *>(uintptr_t(at)), &mbi, sizeof(mbi)))
      return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !mbi.Protect)
      return false;
    at = uint64_t(uintptr_t(mbi.BaseAddress)) + mbi.RegionSize;
  }
  return true;
}

/* DXMT's modules: this one and the ones it works with */
bool
IsDxmtModule(HMODULE module) {
  if (!module)
    return false;
  HMODULE self = nullptr;
  GetModuleHandleExA(
      GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
      reinterpret_cast<LPCSTR>(&IsDxmtModule), &self
  );
  return module == self || module == GetModuleHandleA("dxgi.dll") || module == GetModuleHandleA("winemetal.dll") ||
         module == GetModuleHandleA("d3d10core.dll");
}

std::atomic<unsigned> g_reports{0};

LONG CALLBACK
Handler(EXCEPTION_POINTERS *info) {
  const EXCEPTION_RECORD *record = info->ExceptionRecord;
  if (!record || record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
    return EXCEPTION_CONTINUE_SEARCH;
  const uint64_t pc = uint64_t(uintptr_t(record->ExceptionAddress));
  char pc_name[MAX_PATH];
  HMODULE pc_module = ModuleOf(pc, pc_name);
  if (!IsDxmtModule(pc_module))
    return EXCEPTION_CONTINUE_SEARCH;
  if (g_reports.fetch_add(1, std::memory_order_relaxed) >= kMaxReports)
    return EXCEPTION_CONTINUE_SEARCH;

  const uint64_t base = uint64_t(uintptr_t(pc_module));
  const uint64_t kind = record->NumberParameters >= 1 ? uint64_t(record->ExceptionInformation[0]) : ~0ull;
  const uint64_t address = record->NumberParameters >= 2 ? uint64_t(record->ExceptionInformation[1]) : 0;
  Output(HeadLine(
      Where(pc_name[0] ? pc_name : "?", pc, base), uint32_t(GetCurrentThreadId()), kind, address, WhereOf(address)
  ));

  /* the code before and after the pc, as far as it can be read */
  uint8_t code[kCodeBefore + kCodeAfter];
  size_t before = kCodeBefore;
  while (before && !Readable(pc - before, before))
    before = before > 8 ? before - 8 : 0;
  const size_t after = Readable(pc, kCodeAfter) ? kCodeAfter : 0;
  if (before + after) {
    std::memcpy(code, reinterpret_cast<const void *>(uintptr_t(pc - before)), before + after);
    Output(CodeLine(Where(pc_name[0] ? pc_name : "?", pc - before, base), code, before + after, before));
  }

  const CONTEXT *c = info->ContextRecord;
  if (!c)
    return EXCEPTION_CONTINUE_SEARCH;
#if defined(__x86_64__) && !defined(__arm64ec__)
  static const char *const names[] = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "r8",
                                      "r9",  "r10", "r11", "r12", "r13", "r14", "r15", "rip"};
  const uint64_t values[] = {c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi, c->Rdi, c->Rbp, c->Rsp, c->R8,
                             c->R9,  c->R10, c->R11, c->R12, c->R13, c->R14, c->R15, c->Rip};
  Output(RegistersLine(names, values, 9, true));
  Output(RegistersLine(names + 9, values + 9, 8, true));
  const uint64_t sp = c->Rsp;
  const char *sp_name = "rsp";
  const size_t slot = 8;
#elif defined(__i386__)
  static const char *const names[] = {"eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp", "eip"};
  const uint64_t values[] = {c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp, c->Eip};
  Output(RegistersLine(names, values, 9, false));
  const uint64_t sp = c->Esp;
  const char *sp_name = "esp";
  const size_t slot = 4;
#else
  return EXCEPTION_CONTINUE_SEARCH; // other machines: the head and the code only
#endif
#ifdef DXMT_FAULT_REGISTERS
  for (size_t i = 0; i < kStackSlots; i++) {
    const uint64_t at = sp + i * slot;
    if (!Readable(at, slot))
      break;
    uint64_t value = 0;
    std::memcpy(&value, reinterpret_cast<const void *>(uintptr_t(at)), slot);
    Output(StackLine(sp_name, i * slot, value, WhereOf(value), slot == 8));
  }
  return EXCEPTION_CONTINUE_SEARCH;
#endif
}

PVOID g_handler = nullptr;
std::atomic<bool> g_installed{false};

} // namespace

void
Install() {
  if (g_installed.exchange(true))
    return;
  g_handler = AddVectoredExceptionHandler(1, Handler);
  /* where the functions added or changed since build 108 are, to place a pc reported by anything
     else (a game's crash handler) */
  char name[MAX_PATH];
  HMODULE self = ModuleOf(uint64_t(uintptr_t(&Install)), name);
  const uint64_t base = uint64_t(uintptr_t(self));
  auto rva = [base](const void *fn) { return Hex(uint64_t(uintptr_t(fn)) - base); };
  Output(
      std::string("dxmt: fault report on (") + (g_handler ? "a vectored handler" : "no handler") + "); " +
      (name[0] ? name : "d3d11.dll") + " at " + Hex(base) + ": faultlog::Install " +
      rva(reinterpret_cast<const void *>(&Install)) + ", d11cs::NoteCall " +
      rva(reinterpret_cast<const void *>(&d11cs::NoteCall)) + ", NoteDeviceCall " +
      rva(reinterpret_cast<const void *>(&d11cs::NoteDeviceCall)) + ", Work " +
      rva(reinterpret_cast<const void *>(&d11cs::Work)) + ", NotePresent " +
      rva(reinterpret_cast<const void *>(&d11cs::NotePresent)) + ", d11log::Write " +
      rva(reinterpret_cast<const void *>(&d11log::Write)) + ", ProcessFirstLines " +
      rva(reinterpret_cast<const void *>(&d11log::ProcessFirstLines)) + ", share::NoteKmtResult " +
      rva(reinterpret_cast<const void *>(&share::NoteKmtResult)) + ", memledger::HoldReport " +
      rva(reinterpret_cast<const void *>(&memledger::HoldReport)) + ", DropReport " +
      rva(reinterpret_cast<const void *>(&memledger::DropReport))
  );
}

void
Remove() {
  if (g_handler) {
    RemoveVectoredExceptionHandler(g_handler);
    g_handler = nullptr;
  }
}

} // namespace dxmt::faultlog
