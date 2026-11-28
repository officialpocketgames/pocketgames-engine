// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 96: the display-settings calls, logged. A settings screen reads the display modes
// and may apply one; DXMT said nothing when those calls succeeded. The first kDisplayLines calls
// per process of each of these are logged with their arguments and result (info, a failure as a
// warning):
//   IDXGISwapChain::ResizeBuffers (and IDXGISwapChain3::ResizeBuffers1), SetFullscreenState,
//   ResizeTarget; IDXGIOutput::GetDisplayModeList (and GetDisplayModeList1: the count returned),
//   FindClosestMatchingMode (and ...1: asked and found), SetGammaControl.
// A call made from inside another logged call of the same DLL (ResizeBuffers1 calling
// ResizeBuffers, FindClosestMatchingMode1 reading the mode list) isn't logged again
// (DisplayCallScope). A call the swap chain makes on its own (its first buffers, leaving
// fullscreen when the window loses the foreground) is logged as DXMT's own (InternalDisplayCall).
//
// The lines are pure (tests/test_display_log.cpp); NoteDisplayCall at the end writes them through
// the logger of the DLL that includes it (d3d11.dll's swap chain, dxgi.dll's output).

#pragma once

#include "../d3d11/d3d11_device_log.hpp" // ResultName

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace dxmt::dxgilog {

constexpr unsigned kDisplayLines = 20;

enum class DisplayCall : unsigned {
  ResizeBuffers,
  ResizeBuffers1,
  SetFullscreenState,
  ResizeTarget,
  GetDisplayModeList,
  GetDisplayModeList1,
  FindClosestMatchingMode,
  FindClosestMatchingMode1,
  SetGammaControl,
  Count
};

inline const char *
DisplayCallName(DisplayCall call) {
  switch (call) {
  case DisplayCall::ResizeBuffers: return "IDXGISwapChain::ResizeBuffers";
  case DisplayCall::ResizeBuffers1: return "IDXGISwapChain3::ResizeBuffers1";
  case DisplayCall::SetFullscreenState: return "IDXGISwapChain::SetFullscreenState";
  case DisplayCall::ResizeTarget: return "IDXGISwapChain::ResizeTarget";
  case DisplayCall::GetDisplayModeList: return "IDXGIOutput::GetDisplayModeList";
  case DisplayCall::GetDisplayModeList1: return "IDXGIOutput1::GetDisplayModeList1";
  case DisplayCall::FindClosestMatchingMode: return "IDXGIOutput::FindClosestMatchingMode";
  case DisplayCall::FindClosestMatchingMode1: return "IDXGIOutput1::FindClosestMatchingMode1";
  case DisplayCall::SetGammaControl: return "IDXGIOutput::SetGammaControl";
  case DisplayCall::Count: break;
  }
  return "?";
}

/* Per call: true for its first kDisplayLines takes. Thread-safe. */
class DisplayCallLimit {
public:
  bool
  take(DisplayCall call) {
    return seen_[unsigned(call)].fetch_add(1, std::memory_order_relaxed) < kDisplayLines;
  }

private:
  std::atomic<unsigned> seen_[unsigned(DisplayCall::Count)] = {};
};

/* The calls running on this thread inside this DLL: only the outermost is logged. */
inline thread_local unsigned t_display_depth = 0;
/* Set while the swap chain makes a call of its own. */
inline thread_local bool t_display_internal = false;

class DisplayCallScope {
public:
  DisplayCallScope() : outer_(t_display_depth++ == 0) {}
  ~DisplayCallScope() { t_display_depth--; }
  DisplayCallScope(const DisplayCallScope &) = delete;
  DisplayCallScope &operator=(const DisplayCallScope &) = delete;

  bool
  outer() const {
    return outer_;
  }

private:
  bool outer_;
};

class InternalDisplayCall {
public:
  InternalDisplayCall() : previous_(t_display_internal) { t_display_internal = true; }
  ~InternalDisplayCall() { t_display_internal = previous_; }
  InternalDisplayCall(const InternalDisplayCall &) = delete;
  InternalDisplayCall &operator=(const InternalDisplayCall &) = delete;

private:
  bool previous_;
};

/* The results these calls give, by name where DXGI names them */
inline std::string
DisplayResultName(int32_t hr) {
  switch (uint32_t(hr)) {
  case 0x087A0001u: return "DXGI_STATUS_OCCLUDED";
  case 0x087A0007u: return "DXGI_STATUS_MODE_CHANGED";
  case 0x087A0008u: return "DXGI_STATUS_MODE_CHANGE_IN_PROGRESS";
  case 0x887A0003u: return "DXGI_ERROR_MORE_DATA";
  case 0x887A0005u: return "DXGI_ERROR_DEVICE_REMOVED";
  case 0x887A0022u: return "DXGI_ERROR_NOT_CURRENTLY_AVAILABLE";
  default: return d11log::ResultName(hr);
  }
}

/* "1920x1080 60000/1000 Hz R8G8B8A8_UNORM, scanline 0, scaling 0" */
inline std::string
ModeText(uint32_t width, uint32_t height, uint32_t numerator, uint32_t denominator, const std::string &format,
         uint32_t scanline, uint32_t scaling) {
  return std::to_string(width) + "x" + std::to_string(height) + " " + std::to_string(numerator) + "/" +
         std::to_string(denominator) + " Hz " + format + ", scanline " + std::to_string(scanline) + ", scaling " +
         std::to_string(scaling);
}

/* "[dxgi] <call>(<arguments>) -> <result>[, <outcome>]", with " (DXMT's own call)" for one the
   swap chain made on its own */
inline std::string
DisplayLine(DisplayCall call, const std::string &args, int32_t hr, const std::string &outcome, bool internal) {
  std::string line = std::string("[dxgi] ") + DisplayCallName(call) + "(" + args + ") -> " + DisplayResultName(hr);
  if (!outcome.empty())
    line += ", " + outcome;
  if (internal)
    line += " (DXMT's own call)";
  return line;
}

/* ResizeBuffers: "count 2, 1920x1080, format R8G8B8A8_UNORM, flags 0x00000002"; a size of 0
   means the window's */
inline std::string
ResizeBuffersArgs(uint32_t count, uint32_t width, uint32_t height, const std::string &format, uint32_t flags) {
  return "count " + std::to_string(count) + ", " + std::to_string(width) + "x" + std::to_string(height) +
         ", format " + format + ", flags " + d11log::Hex32(flags);
}

/* SetFullscreenState: "fullscreen, an output" / "windowed, no output" */
inline std::string
FullscreenArgs(bool fullscreen, bool output) {
  return std::string(fullscreen ? "fullscreen" : "windowed") + (output ? ", an output" : ", no output");
}

/* GetDisplayModeList: "format R8G8B8A8_UNORM, flags 0x00000001, room for 0 modes" ("count only"
   without a list); the outcome is "<n> modes" */
inline std::string
ModeListArgs(const std::string &format, uint32_t flags, bool list, uint32_t room) {
  return "format " + format + ", flags " + d11log::Hex32(flags) +
         (list ? ", room for " + std::to_string(room) + " modes" : std::string(", count only"));
}

inline std::string
ModeCountText(uint32_t modes) {
  return std::to_string(modes) + (modes == 1 ? " mode" : " modes");
}

/* SetGammaControl: the scale, the offset and the curve at its first, middle and last point */
struct GammaPoint {
  float r = 0, g = 0, b = 0;
};

inline std::string
GammaText(const GammaPoint &v) {
  char text[64];
  std::snprintf(text, sizeof(text), "%.3g,%.3g,%.3g", double(v.r), double(v.g), double(v.b));
  return text;
}

inline std::string
GammaArgs(const GammaPoint &scale, const GammaPoint &offset, const GammaPoint &first, const GammaPoint &middle,
          const GammaPoint &last) {
  return "scale " + GammaText(scale) + ", offset " + GammaText(offset) + ", curve " + GammaText(first) + " / " +
         GammaText(middle) + " / " + GammaText(last);
}

} // namespace dxmt::dxgilog

/* The writer: the line `make()` builds, among the call's first kDisplayLines, through the logger
   of the including DLL. */
#ifndef DXGI_DISPLAY_LOG_PURE
#include "log/log.hpp"

namespace dxmt::dxgilog {

inline DisplayCallLimit &
ProcessDisplayLimit() {
  static DisplayCallLimit limit;
  return limit;
}

template <typename Make>
void
NoteDisplayCall(DisplayCall call, int32_t hr, Make &&make) {
  if (!ProcessDisplayLimit().take(call))
    return;
  const std::string line = make();
  if (hr < 0)
    Logger::warn(line);
  else
    Logger::info(line);
}

} // namespace dxmt::dxgilog
#endif
