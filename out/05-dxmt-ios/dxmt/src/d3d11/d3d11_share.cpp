// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 91: the sharing lines of the process (d3d11_share.hpp's ShareLog) through the
// logger, on the monotonic clock, and a WMTTextureInfo's description for the opener's check.
// Spec 05 item 95: the first 20 D3DKMT results in full (NoteKmtResult).

#include "d3d11_share.hpp"

#include "log/log.hpp"
#include "winemetal.h"

#include <chrono>

namespace dxmt::share {

namespace {

ShareLog &
ProcessLog() {
  static ShareLog log;
  return log;
}

uint64_t
NowMs() {
  const auto ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count();
  return ms > 0 ? uint64_t(ms) : 1;
}

void
Write(const std::vector<ShareLog::Out> &lines) {
  for (const auto &out : lines) {
    if (out.warn)
      Logger::warn(out.line);
    else
      Logger::info(out.line);
  }
}

} // namespace

bool
Note(const std::string &kind, bool warn, const std::string &line) {
  const auto out = ProcessLog().note(kind, warn, line, NowMs());
  const bool wrote = !out.empty() && out.front().line == line; // spec 05 item 95: the line itself
  Write(out);
  return wrote;
}

/* Spec 05 item 95: a D3DKMT call's line. The first 20 results per process are each written in
   full once, by item 91's log (its kind's first) or here; the others as item 91 does. */
void
NoteKmtResult(const char *call, uint32_t status, const std::string &detail) {
  const std::string line = KmtLine(call, status, detail);
  const bool first = d11log::ProcessFirstLines().take(d11log::Kind::Kmt);
  if (!Note(std::string(call) + (status ? " failed" : ""), status != 0, line) && first)
    d11log::Write(status != 0, line);
}

void
Tick() {
  ShareLog &log = ProcessLog();
  if (!log.pending())
    return;
  Write(log.tick(NowMs()));
}

Desc
DescOf(const WMTTextureInfo &info) {
  Desc desc;
  desc.type = uint32_t(info.type);
  desc.format = uint32_t(info.pixel_format);
  desc.width = info.width;
  desc.height = info.height;
  desc.depth = info.depth;
  desc.array_length = info.array_length;
  desc.mip_levels = info.mipmap_level_count;
  desc.samples = info.sample_count;
  return desc;
}

} // namespace dxmt::share
