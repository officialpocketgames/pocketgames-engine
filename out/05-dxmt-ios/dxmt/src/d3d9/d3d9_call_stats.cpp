// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarifications 3 and 4: the call-statistics switch, the one counter table,
// the period clock and the report lines (see d3d9_call_stats.hpp).
// Spec 07 clarification 11: the capability checks' and the shaders-created lines.

#include "d3d9_call_stats.hpp"
#include "d3d9_caps_log.hpp" // spec 07 clarification 11

#include "d3d9_ios_policy.hpp"
#include "log/log.hpp"
#include "util_env.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <string>
#include <vector>

namespace dxmt::d9cs {

namespace {

bool
ReadSwitch() {
  const std::string value = env::getEnvVar("DXMT_D9_CALL_STATS");
  return d9ios::ParseSwitch(value.c_str(), false);
}

/* The monotonic clock the frontend already uses (queries, raster status). */
uint64_t
NowNs() {
  const auto ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  return ns > 0 ? uint64_t(ns) : 1;
}

// Constant-initialised: usable before any dynamic initialiser runs.
CallTable g_table;
std::atomic<uint32_t> g_device_thread{0};
std::atomic<bool> g_reporting{false};

} // namespace

bool g_enabled = ReadSwitch();

void
NoteCall(unsigned id) {
  g_table.count(id);
  const uint32_t device_thread = g_device_thread.load(std::memory_order_relaxed);
  if (device_thread != 0 && uint32_t(::GetCurrentThreadId()) != device_thread)
    g_table.countOtherThread();
}

void
NoteExport(unsigned id) {
  g_table.startIfIdle(NowNs());
  NoteCall(id);
}

void
NotePresent(unsigned id) {
  const uint64_t now = NowNs();
  g_table.startIfIdle(now);
  if (g_table.reportDue(now) && !g_reporting.exchange(true, std::memory_order_acquire)) {
    std::vector<std::string> lines;
    // Checked again: another thread's Present may have reported meanwhile.
    if (g_table.reportDue(now))
      lines = g_table.takeReport(now);
    g_reporting.store(false, std::memory_order_release);
    // Clarification 4: a summary line and short "top" lines, one message each.
    for (const auto &line : lines)
      Logger::info(line);
  }
  g_table.countPresent();
  NoteCall(id);
}

void
NoteDeviceThread() {
  if (g_enabled)
    g_device_thread.store(uint32_t(::GetCurrentThreadId()), std::memory_order_relaxed);
}

} // namespace dxmt::d9cs

/* Spec 07 clarification 5: the failed-call lines, in every build; clarification 7: their
   repeat lines. */
namespace dxmt::d9fail {

Limiter &
ProcessLimiter() {
  static Limiter limiter;
  return limiter;
}

void
Write(const std::string &line) {
  Logger::warn(line);
}

uint64_t
NowNs() {
  return d9cs::NowNs();
}

/* Clarification 8: the shader creates' own logs */
ShaderFailLog &
ProcessShaderLog(bool pixel) {
  static ShaderFailLog vertex, pixel_log;
  return pixel ? pixel_log : vertex;
}

/* Clarification 11: the capability checks' non-OK answers, and the shaders created */
d9caps::CheckLog &
ProcessCheckLog() {
  static d9caps::CheckLog log;
  return log;
}

d9caps::ShaderCounts &
ProcessShaderCounts() {
  static d9caps::ShaderCounts counts;
  return counts;
}

void
NoteCheckAnswer(const char *name, int32_t hr, const std::string &args) {
  std::string line = ProcessCheckLog().take(name, hr, args, NowNs());
  if (!line.empty())
    Logger::info(line);
  Tick();
}

void
NoteShaderCreated(uint32_t token) {
  ProcessShaderCounts().add(token, NowNs());
  Tick();
}

/* Clarification 14 */
d9caps::FormatAnswerLog &
ProcessFormatLog() {
  static d9caps::FormatAnswerLog log;
  return log;
}

d9caps::MultiSampleLog &
ProcessMultiSampleLog() {
  static d9caps::MultiSampleLog log;
  return log;
}

void
NoteFormatAnswer(uint32_t adapter, uint32_t device_type, uint32_t adapter_format, uint32_t usage, uint32_t rtype,
                 uint32_t format, int32_t hr) {
  d9caps::FormatKey key;
  key.adapter = adapter;
  key.device_type = device_type;
  key.adapter_format = adapter_format;
  key.usage = usage;
  key.rtype = rtype;
  key.format = format;
  key.hr = hr;
  if (ProcessFormatLog().take(key, NowNs()))
    Logger::info(d9caps::FormatAnswerLine(key));
  Tick();
}

void
NoteMultiSampleAnswer(uint32_t format, uint32_t type, int32_t hr) {
  ProcessMultiSampleLog().take(format, type, hr, NowNs());
  Tick();
}

/* Clarification 7: from a failing call and from every Present (clarification 8: the shader
   creates' counts too; clarification 11: the capability checks' count and the shaders-created
   summary, also from a check answered and a shader created). */
void
Tick() {
  Limiter &limiter = ProcessLimiter();
  ShaderFailLog &vs = ProcessShaderLog(false), &ps = ProcessShaderLog(true);
  d9caps::CheckLog &checks = ProcessCheckLog();
  d9caps::ShaderCounts &created = ProcessShaderCounts();
  d9caps::FormatAnswerLog &formats = ProcessFormatLog();     // clarification 14
  d9caps::MultiSampleLog &samples = ProcessMultiSampleLog(); // clarification 14
  const uint64_t checks_due = checks.dueNs(), created_due = created.dueNs();
  const uint64_t formats_due = formats.dueNs(), samples_due = samples.dueNs();
  if (!limiter.pending() && !vs.pending() && !ps.pending() && !checks_due && !created_due && !formats_due &&
      !samples_due)
    return;
  const uint64_t now = NowNs();
  for (const auto &line : limiter.repeatLines(now))
    Write(line);
  for (ShaderFailLog *log : {&vs, &ps}) {
    std::string line = log->repeatLine(now);
    if (!line.empty())
      Write(line);
  }
  if (checks_due && now >= checks_due) {
    std::string line = checks.countLine(now);
    if (!line.empty())
      Logger::info(line);
  }
  if (created_due && now >= created_due) {
    std::string line = created.line(now);
    if (!line.empty())
      Logger::info(line);
  }
  if (formats_due && now >= formats_due) {
    std::string line = formats.countLine(now);
    if (!line.empty())
      Logger::info(line);
  }
  if (samples_due && now >= samples_due) {
    for (const auto &line : samples.lines(now))
      Logger::info(line);
  }
}

} // namespace dxmt::d9fail
