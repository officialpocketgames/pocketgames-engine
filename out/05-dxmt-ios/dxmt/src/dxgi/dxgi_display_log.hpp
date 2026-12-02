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
//
// Spec 05 item 99 (where a size 3x the virtual monitor comes from, in some starts), with the same
// limit per kind:
//   - IDXGIOutput::GetDesc and IDXGIOutput6::GetDesc1: DesktopCoordinates;
//   - the mode-list lines list the modes returned (up to kModeEntries), not only their count;
//   - the output's lines say which module called (ModuleSuffix): the swap chain's own calls into
//     dxgi.dll (entering fullscreen, GetContainingOutput) come from d3d11.dll, which item 96's
//     thread-local marker can't say across the two DLLs;
//   - IDXGIFactory::CreateSwapChain and IDXGIFactory2::CreateSwapChainForHwnd: the program's own
//     description, before the factory fills a 0 size from the window (SwapChainAskArgs);
//   - each swap chain at its creation: its description's size and its buffers', the screen and
//     client size and the DPI the creating thread sees (SwapChainLine);
//   - CreateTexture2D with a render-target or depth-stencil bind larger than the process's largest
//     swap chain so far, once per size (LargeTargetLine, SwapChainExtent, SizeOnce).
// dxmt/dxmt_layer_log.hpp has the line for the layer sizes DXMT reads.

#pragma once

#include "../d3d11/d3d11_device_log.hpp" // ResultName

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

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
  GetDesc,                // spec 05 item 99
  GetDesc1,               // spec 05 item 99
  CreateSwapChain,        // spec 05 item 99
  CreateSwapChainForHwnd, // spec 05 item 99
  SwapChainCreated,       // spec 05 item 99
  LargeTarget,            // spec 05 item 99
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
  case DisplayCall::GetDesc: return "IDXGIOutput::GetDesc";
  case DisplayCall::GetDesc1: return "IDXGIOutput6::GetDesc1";
  case DisplayCall::CreateSwapChain: return "IDXGIFactory::CreateSwapChain";
  case DisplayCall::CreateSwapChainForHwnd: return "IDXGIFactory2::CreateSwapChainForHwnd";
  case DisplayCall::SwapChainCreated: return "swap chain created";
  case DisplayCall::LargeTarget: return "ID3D11Device::CreateTexture2D";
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

/* Spec 05 item 99: " (from <module>)" for the module a call came from, " (DXMT's own call, from
   d3d11.dll)" when that is one of DXMT's DLLs, "" when it isn't known. Case-insensitive. */
inline std::string
ModuleSuffix(const std::string &module) {
  if (module.empty())
    return "";
  std::string lower;
  for (char c : module)
    lower += (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
  for (const char *own : {"d3d11.dll", "d3d10core.dll", "dxgi.dll", "d3d9.dll", "winemetal.dll"})
    if (lower == own)
      return " (DXMT's own call, from " + module + ")";
  return " (from " + module + ")";
}

/* "[dxgi] <call>(<arguments>) -> <result>[, <outcome>]", with " (DXMT's own call)" for one the
   swap chain made on its own, and (spec 05 item 99) the calling module's suffix when given */
inline std::string
DisplayLine(DisplayCall call, const std::string &args, int32_t hr, const std::string &outcome, bool internal,
            const std::string &caller = std::string()) {
  std::string line = std::string("[dxgi] ") + DisplayCallName(call) + "(" + args + ") -> " + DisplayResultName(hr);
  if (!outcome.empty())
    line += ", " + outcome;
  if (internal)
    line += " (DXMT's own call)";
  else
    line += ModuleSuffix(caller);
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

/* ---- spec 05 item 99 ---- */

inline std::string
SizeText(uint32_t width, uint32_t height) {
  return std::to_string(width) + "x" + std::to_string(height);
}

/* IDXGIOutput::GetDesc: "desktop 0,0 to 1280,720 (1280x720)" */
inline std::string
DesktopText(int32_t left, int32_t top, int32_t right, int32_t bottom) {
  return "desktop " + std::to_string(left) + "," + std::to_string(top) + " to " + std::to_string(right) + "," +
         std::to_string(bottom) + " (" + std::to_string(int64_t(right) - left) + "x" +
         std::to_string(int64_t(bottom) - top) + ")";
}

/* A mode the list returned */
struct ModeEntry {
  uint32_t width = 0, height = 0, numerator = 0, denominator = 0;
};

constexpr size_t kModeEntries = 24;

/* The modes a list call wrote, appended to its count: ": 640x480@60/1, 800x600@60/1"; past
   kModeEntries ", and <n> more"; "" when none was written */
inline std::string
ModeEntriesText(const ModeEntry *entries, size_t written) {
  if (!entries || written == 0)
    return "";
  const size_t shown = written < kModeEntries ? written : kModeEntries;
  std::string text = ":";
  for (size_t i = 0; i < shown; i++)
    text += std::string(i ? ", " : " ") + SizeText(entries[i].width, entries[i].height) + "@" +
            std::to_string(entries[i].numerator) + "/" + std::to_string(entries[i].denominator);
  if (written > shown)
    text += ", and " + std::to_string(written - shown) + " more";
  return text;
}

/* The DPI the creating thread sees; 0 where the call isn't there */
struct DpiView {
  uint32_t system = 0;    // GetDpiForSystem
  uint32_t window = 0;    // GetDpiForWindow(the swap chain's window)
  uint32_t screen_dc = 0; // GetDeviceCaps(GetDC(NULL), LOGPIXELSX)
  int awareness = -2;     // GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext()); -2: not known
};

/* DPI_AWARENESS's values */
inline std::string
AwarenessName(int awareness) {
  switch (awareness) {
  case -2: return "not known";
  case -1: return "invalid";
  case 0: return "unaware";
  case 1: return "system aware";
  case 2: return "per-monitor aware";
  default: return "awareness " + std::to_string(awareness);
  }
}

/* "DPI system 96, window 96, screen DC 96, thread unaware"; "?" for a value not known */
inline std::string
DpiText(const DpiView &dpi) {
  auto number = [](uint32_t v) { return v ? std::to_string(v) : std::string("?"); };
  return "DPI system " + number(dpi.system) + ", window " + number(dpi.window) + ", screen DC " +
         number(dpi.screen_dc) + ", thread " + AwarenessName(dpi.awareness);
}

/* A factory's CreateSwapChain(ForHwnd): "asked 0x0 (the window's client area) R8G8B8A8_UNORM,
   2 buffers, windowed", the program's own description */
inline std::string
SwapChainAskArgs(uint32_t width, uint32_t height, const std::string &format, uint32_t buffers, bool windowed) {
  return "asked " + SizeText(width, height) + (width == 0 || height == 0 ? " (the window's client area) " : " ") +
         format + ", " + std::to_string(buffers) + (buffers == 1 ? " buffer, " : " buffers, ") +
         (windowed ? "windowed" : "fullscreen");
}

/* A swap chain at its creation */
struct SwapChainSizes {
  unsigned number = 0;
  uint32_t asked_width = 0, asked_height = 0; // its description's (a factory fills a 0 from the window first)
  uint32_t made_width = 0, made_height = 0;   // its buffers'
  std::string format;
  uint32_t buffers = 0;
  bool windowed = true;
  uint32_t screen_width = 0, screen_height = 0; // SM_CXSCREEN, SM_CYSCREEN
  uint32_t client_width = 0, client_height = 0; // GetClientRect of its window, 0x0 when empty
  DpiView dpi;
};

/* "[dxgi] swap chain 1 created: description 1280x720, made 1280x720 R8G8B8A8_UNORM, 2 buffers,
   windowed; screen 1280x720, client area 1280x720; DPI system 96, window 96, screen DC 96, thread
   unaware" ("description 0x0 (the window's client area)" when it had no size) */
inline std::string
SwapChainLine(const SwapChainSizes &s) {
  const bool from_window = s.asked_width == 0 || s.asked_height == 0;
  return "[dxgi] swap chain " + std::to_string(s.number) + " created: description " +
         SizeText(s.asked_width, s.asked_height) + (from_window ? " (the window's client area)" : "") + ", made " +
         SizeText(s.made_width, s.made_height) + " " + s.format + ", " + std::to_string(s.buffers) +
         (s.buffers == 1 ? " buffer, " : " buffers, ") + (s.windowed ? "windowed" : "fullscreen") + "; screen " +
         SizeText(s.screen_width, s.screen_height) + ", client area " + SizeText(s.client_width, s.client_height) +
         "; " + DpiText(s.dpi);
}

/* The process's largest swap chain buffers so far: the largest width and the largest height
   (each over every swap chain and resize). Thread-safe. */
class SwapChainExtent {
public:
  void
  note(uint32_t width, uint32_t height) {
    raise(width_, width);
    raise(height_, height);
    any_.store(true, std::memory_order_release);
  }

  bool
  any() const {
    return any_.load(std::memory_order_acquire);
  }

  uint32_t
  width() const {
    return width_.load(std::memory_order_relaxed);
  }

  uint32_t
  height() const {
    return height_.load(std::memory_order_relaxed);
  }

private:
  static void
  raise(std::atomic<uint32_t> &value, uint32_t to) {
    uint32_t current = value.load(std::memory_order_relaxed);
    while (to > current && !value.compare_exchange_weak(current, to, std::memory_order_relaxed)) {
    }
  }

  std::atomic<uint32_t> width_{0}, height_{0};
  std::atomic<bool> any_{false};
};

constexpr uint32_t kBindRenderTarget = 0x20; // D3D11_BIND_RENDER_TARGET
constexpr uint32_t kBindDepthStencil = 0x40; // D3D11_BIND_DEPTH_STENCIL

/* A render-target or depth-stencil texture wider or taller than every swap chain so far; with no
   swap chain yet, every such texture */
inline bool
IsLargeTarget(uint32_t width, uint32_t height, uint32_t bind, const SwapChainExtent &extent) {
  if (!(bind & (kBindRenderTarget | kBindDepthStencil)))
    return false;
  if (!extent.any())
    return true;
  return width > extent.width() || height > extent.height();
}

/* true for the first take of each size, up to `cap` sizes (then false). Thread-safe. */
class SizeOnce {
public:
  explicit SizeOnce(size_t cap = kDisplayLines) : cap_(cap) {}

  bool
  first(uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &size : sizes_)
      if (size.first == width && size.second == height)
        return false;
    if (sizes_.size() >= cap_)
      return false;
    sizes_.emplace_back(width, height);
    return true;
  }

private:
  std::mutex mutex_;
  std::vector<std::pair<uint32_t, uint32_t>> sizes_;
  size_t cap_;
};

/* "depth-stencil (bind 0x00000048)", "render target, depth-stencil (…)" */
inline std::string
TargetBindText(uint32_t bind) {
  std::string kinds;
  if (bind & kBindRenderTarget)
    kinds = "render target";
  if (bind & kBindDepthStencil)
    kinds += kinds.empty() ? "depth-stencil" : ", depth-stencil";
  return kinds + " (bind " + d11log::Hex32(bind) + ")";
}

/* The return address of the outermost of nested entry points on this thread (D3D10's
   CreateTexture2D, then D3D11's, then CreateTexture2D1), so a line names the program's module and
   not this DLL's own forwarding */
inline thread_local const void *t_outer_caller = nullptr;

class OuterCaller {
public:
  explicit OuterCaller(const void *return_address) : set_(t_outer_caller == nullptr) {
    if (set_)
      t_outer_caller = return_address;
  }
  ~OuterCaller() {
    if (set_)
      t_outer_caller = nullptr;
  }
  OuterCaller(const OuterCaller &) = delete;
  OuterCaller &operator=(const OuterCaller &) = delete;

  static const void *
  get() {
    return t_outer_caller;
  }

private:
  bool set_;
};

/* A large target's texture */
struct TargetTexture {
  uint32_t width = 0, height = 0, mips = 0, layers = 0, samples = 0, bind = 0;
  std::string format;
};

/* "[d3d11] ID3D11Device::CreateTexture2D(3840x2160 D24_UNORM_S8_UINT, depth-stencil (bind
   0x00000040), 1 mip, 1 layer, 1 sample) -> S_OK, larger than the largest swap chain so far
   (1280x720)"; "no swap chain yet" before the first */
inline std::string
LargeTargetLine(const TargetTexture &t, int32_t hr, const SwapChainExtent &extent, const std::string &caller) {
  return "[d3d11] " + std::string(DisplayCallName(DisplayCall::LargeTarget)) + "(" + SizeText(t.width, t.height) +
         " " + t.format + ", " + TargetBindText(t.bind) + ", " + std::to_string(t.mips) +
         (t.mips == 1 ? " mip, " : " mips, ") + std::to_string(t.layers) + (t.layers == 1 ? " layer, " : " layers, ") +
         std::to_string(t.samples) + (t.samples == 1 ? " sample" : " samples") + ") -> " + DisplayResultName(hr) +
         (extent.any() ? ", larger than the largest swap chain so far (" + SizeText(extent.width(), extent.height()) +
                             ")"
                       : std::string(", no swap chain yet")) +
         ModuleSuffix(caller);
}

} // namespace dxmt::dxgilog

/* The writer: the line `make()` builds, among the call's first kDisplayLines, through the logger
   of the including DLL. */
#ifndef DXGI_DISPLAY_LOG_PURE
#include <windows.h>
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

/* Spec 05 item 99: the including DLL's largest swap chain (d3d11.dll: its swap chains and
   textures), and the large-target sizes already logged */
inline SwapChainExtent &
ProcessSwapChainExtent() {
  static SwapChainExtent extent;
  return extent;
}

inline SizeOnce &
ProcessLargeTargetSizes() {
  static SizeOnce sizes;
  return sizes;
}

/* The file name of the module holding `address` ("game.exe"), "" when none does. On ARM64EC an
   x64 caller enters through this DLL's own entry thunk, so a return address in this DLL reads as
   "x64 code" there (an outermost call from this DLL itself is never logged). */
inline std::string
ModuleOfAddress(const void *address) {
  HMODULE module = nullptr;
  if (!address || !::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        reinterpret_cast<LPCSTR>(address), &module))
    return "";
#if defined(__arm64ec__) || defined(_M_ARM64EC)
  HMODULE self = nullptr;
  if (::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&ModuleOfAddress), &self) &&
      self == module)
    return "x64 code";
#endif
  char path[MAX_PATH] = {};
  const DWORD length = ::GetModuleFileNameA(module, path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH)
    return "";
  std::string name(path, length);
  const size_t slash = name.find_last_of("\\/");
  return slash == std::string::npos ? name : name.substr(slash + 1);
}

/* The DPI this thread sees, through the calls a program would make; each found by name, so the
   DLL's imports don't change and a missing one reads as not known */
inline DpiView
QueryDpi(HWND window) {
  DpiView dpi;
  if (HMODULE user32 = ::GetModuleHandleA("user32.dll")) {
    using GetDpiForSystemFn = UINT(WINAPI *)(void);
    using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
    using GetThreadContextFn = void *(WINAPI *)(void);
    using GetAwarenessFn = int(WINAPI *)(void *);
    using GetDCFn = HDC(WINAPI *)(HWND);
    using ReleaseDCFn = int(WINAPI *)(HWND, HDC);
    if (auto f = reinterpret_cast<GetDpiForSystemFn>(::GetProcAddress(user32, "GetDpiForSystem")))
      dpi.system = f();
    if (auto f = reinterpret_cast<GetDpiForWindowFn>(::GetProcAddress(user32, "GetDpiForWindow")); f && window)
      dpi.window = f(window);
    auto context = reinterpret_cast<GetThreadContextFn>(::GetProcAddress(user32, "GetThreadDpiAwarenessContext"));
    auto awareness = reinterpret_cast<GetAwarenessFn>(::GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext"));
    if (context && awareness)
      dpi.awareness = awareness(context());
    auto get_dc = reinterpret_cast<GetDCFn>(::GetProcAddress(user32, "GetDC"));
    auto release_dc = reinterpret_cast<ReleaseDCFn>(::GetProcAddress(user32, "ReleaseDC"));
    HMODULE gdi32 = ::GetModuleHandleA("gdi32.dll");
    using GetDeviceCapsFn = int(WINAPI *)(HDC, int);
    auto caps = gdi32 ? reinterpret_cast<GetDeviceCapsFn>(::GetProcAddress(gdi32, "GetDeviceCaps")) : nullptr;
    if (get_dc && release_dc && caps) {
      if (HDC dc = get_dc(nullptr)) {
        const int value = caps(dc, LOGPIXELSX);
        dpi.screen_dc = value > 0 ? uint32_t(value) : 0;
        release_dc(nullptr, dc);
      }
    }
  }
  return dpi;
}

/* A swap chain at its creation (d3d11.dll's constructor, after its first buffers): its number in
   the process, its description's size and the buffers', the screen and its window's client area
   and the DPI the creating thread sees */
inline unsigned
NextSwapChainNumber() {
  static std::atomic<unsigned> counter{0};
  return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

template <typename FormatName>
void
NoteSwapChainCreated(HWND window, uint32_t described_width, uint32_t described_height, uint32_t made_width,
                     uint32_t made_height, uint32_t buffers, bool windowed, FormatName &&format_name) {
  const unsigned number = NextSwapChainNumber();
  NoteDisplayCall(DisplayCall::SwapChainCreated, 0, [&] {
    SwapChainSizes s;
    s.number = number;
    s.asked_width = described_width;
    s.asked_height = described_height;
    s.made_width = made_width;
    s.made_height = made_height;
    s.format = format_name();
    s.buffers = buffers;
    s.windowed = windowed;
    const int screen_width = ::GetSystemMetrics(SM_CXSCREEN), screen_height = ::GetSystemMetrics(SM_CYSCREEN);
    s.screen_width = screen_width > 0 ? uint32_t(screen_width) : 0;
    s.screen_height = screen_height > 0 ? uint32_t(screen_height) : 0;
    RECT client = {};
    if (window && ::GetClientRect(window, &client) && client.right > client.left && client.bottom > client.top) {
      s.client_width = uint32_t(client.right - client.left);
      s.client_height = uint32_t(client.bottom - client.top);
    }
    s.dpi = QueryDpi(window);
    return SwapChainLine(s);
  });
}

/* A CreateTexture2D the program made: logged when it is a large target, once per size */
template <typename FormatName>
void
NoteLargeTarget(const TargetTexture &texture, int32_t hr, const void *caller, FormatName &&format_name) {
  if (!IsLargeTarget(texture.width, texture.height, texture.bind, ProcessSwapChainExtent()))
    return;
  if (!ProcessLargeTargetSizes().first(texture.width, texture.height))
    return;
  NoteDisplayCall(DisplayCall::LargeTarget, hr, [&] {
    TargetTexture named = texture;
    named.format = format_name();
    return LargeTargetLine(named, hr, ProcessSwapChainExtent(), ModuleOfAddress(caller));
  });
}

} // namespace dxmt::dxgilog
#endif
