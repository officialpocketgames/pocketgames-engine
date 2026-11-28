// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 96 (dxgi/dxgi_display_log.hpp): the display-settings call lines, the first 20 per
// call, the nesting and DXMT's own calls, and the result names against the MinGW-w64 dxgi.h.

#include "test_common.hpp"

#define DXGI_DISPLAY_LOG_PURE 1
#include "dxgi_display_log.hpp"

#include <dxgi.h>

#include <string>
#include <thread>

using namespace dxmt::dxgilog;

#define CHECK_STR(a, b)                                                                                                \
  do {                                                                                                                 \
    g_checks++;                                                                                                        \
    const std::string sa_ = (a), sb_ = (b);                                                                            \
    if (sa_ != sb_) {                                                                                                  \
      g_failures++;                                                                                                    \
      std::printf("FAIL %s:%d:\n  got  %s\n  want %s\n", __FILE__, __LINE__, sa_.c_str(), sb_.c_str());               \
    }                                                                                                                  \
  } while (0)

namespace {

void
TestLines() {
  CHECK_STR(
      DisplayLine(
          DisplayCall::ResizeBuffers, ResizeBuffersArgs(2, 1920, 1080, "DXGI_FORMAT_R8G8B8A8_UNORM", 0x2), 0,
          "buffers now 1920x1080 DXGI_FORMAT_R8G8B8A8_UNORM", false
      ),
      "[dxgi] IDXGISwapChain::ResizeBuffers(count 2, 1920x1080, format DXGI_FORMAT_R8G8B8A8_UNORM, flags 0x00000002) "
      "-> S_OK, buffers now 1920x1080 DXGI_FORMAT_R8G8B8A8_UNORM"
  );
  CHECK_STR(
      DisplayLine(
          DisplayCall::ResizeBuffers, ResizeBuffersArgs(0, 0, 0, "DXGI_FORMAT_UNKNOWN", 0), 0, "buffers now 2532x1170",
          true
      ),
      "[dxgi] IDXGISwapChain::ResizeBuffers(count 0, 0x0, format DXGI_FORMAT_UNKNOWN, flags 0x00000000) -> S_OK, "
      "buffers now 2532x1170 (DXMT's own call)"
  );
  CHECK_STR(DisplayLine(DisplayCall::SetFullscreenState, FullscreenArgs(true, false), 0, "now fullscreen", false),
            "[dxgi] IDXGISwapChain::SetFullscreenState(fullscreen, no output) -> S_OK, now fullscreen");
  CHECK_STR(FullscreenArgs(false, true), "windowed, an output");
  CHECK_STR(
      DisplayLine(
          DisplayCall::ResizeTarget, ModeText(1280, 720, 60000, 1000, "DXGI_FORMAT_R8G8B8A8_UNORM", 0, 0),
          int32_t(DXGI_ERROR_INVALID_CALL), "", false
      ),
      "[dxgi] IDXGISwapChain::ResizeTarget(1280x720 60000/1000 Hz DXGI_FORMAT_R8G8B8A8_UNORM, scanline 0, scaling 0) "
      "-> DXGI_ERROR_INVALID_CALL"
  );
  CHECK_STR(
      DisplayLine(
          DisplayCall::GetDisplayModeList, ModeListArgs("DXGI_FORMAT_R8G8B8A8_UNORM", 0x1, false, 0), 0,
          ModeCountText(12), false
      ),
      "[dxgi] IDXGIOutput::GetDisplayModeList(format DXGI_FORMAT_R8G8B8A8_UNORM, flags 0x00000001, count only) -> "
      "S_OK, 12 modes"
  );
  CHECK_STR(
      DisplayLine(
          DisplayCall::GetDisplayModeList1, ModeListArgs("DXGI_FORMAT_B8G8R8A8_UNORM", 0, true, 4),
          int32_t(DXGI_ERROR_MORE_DATA), "more than " + ModeCountText(4), false
      ),
      "[dxgi] IDXGIOutput1::GetDisplayModeList1(format DXGI_FORMAT_B8G8R8A8_UNORM, flags 0x00000000, room for 4 "
      "modes) -> DXGI_ERROR_MORE_DATA, more than 4 modes"
  );
  CHECK_STR(ModeCountText(1), "1 mode");
  CHECK_STR(ModeCountText(0), "0 modes");
  CHECK_STR(
      DisplayLine(
          DisplayCall::FindClosestMatchingMode, "asked " + ModeText(1280, 720, 0, 0, "DXGI_FORMAT_UNKNOWN", 0, 0), 0,
          "found " + ModeText(1334, 750, 60, 1, "DXGI_FORMAT_R8G8B8A8_UNORM", 1, 0), false
      ),
      "[dxgi] IDXGIOutput::FindClosestMatchingMode(asked 1280x720 0/0 Hz DXGI_FORMAT_UNKNOWN, scanline 0, scaling 0) "
      "-> S_OK, found 1334x750 60/1 Hz DXGI_FORMAT_R8G8B8A8_UNORM, scanline 1, scaling 0"
  );
  CHECK_STR(DisplayCallName(DisplayCall::FindClosestMatchingMode1), "IDXGIOutput1::FindClosestMatchingMode1");
  CHECK_STR(DisplayCallName(DisplayCall::ResizeBuffers1), "IDXGISwapChain3::ResizeBuffers1");
  CHECK_STR(
      DisplayLine(
          DisplayCall::SetGammaControl, GammaArgs({1, 1, 1}, {0, 0, 0}, {0, 0, 0}, {0.25f, 0.25f, 0.25f}, {0.5f, 0.5f, 0.5f}),
          0, "", false
      ),
      "[dxgi] IDXGIOutput::SetGammaControl(scale 1,1,1, offset 0,0,0, curve 0,0,0 / 0.25,0.25,0.25 / 0.5,0.5,0.5) "
      "-> S_OK"
  );

  /* the results by name, the values from dxgi.h */
  CHECK_STR(DisplayResultName(int32_t(DXGI_STATUS_OCCLUDED)), "DXGI_STATUS_OCCLUDED");
  CHECK_STR(DisplayResultName(int32_t(DXGI_STATUS_MODE_CHANGED)), "DXGI_STATUS_MODE_CHANGED");
  CHECK_STR(DisplayResultName(int32_t(DXGI_STATUS_MODE_CHANGE_IN_PROGRESS)), "DXGI_STATUS_MODE_CHANGE_IN_PROGRESS");
  CHECK_STR(DisplayResultName(int32_t(DXGI_ERROR_MORE_DATA)), "DXGI_ERROR_MORE_DATA");
  CHECK_STR(DisplayResultName(int32_t(DXGI_ERROR_DEVICE_REMOVED)), "DXGI_ERROR_DEVICE_REMOVED");
  CHECK_STR(DisplayResultName(int32_t(DXGI_ERROR_NOT_CURRENTLY_AVAILABLE)), "DXGI_ERROR_NOT_CURRENTLY_AVAILABLE");
  CHECK_STR(DisplayResultName(int32_t(DXGI_ERROR_INVALID_CALL)), "DXGI_ERROR_INVALID_CALL");
  CHECK_STR(DisplayResultName(int32_t(DXGI_ERROR_NOT_FOUND)), "DXGI_ERROR_NOT_FOUND");
  CHECK_STR(DisplayResultName(int32_t(DXGI_ERROR_UNSUPPORTED)), "DXGI_ERROR_UNSUPPORTED");
  CHECK_STR(DisplayResultName(int32_t(0x087A0002u)), "0x087a0002"); // a status not named
}

void
TestLimit() {
  DisplayCallLimit limit;
  unsigned taken = 0;
  for (int i = 0; i < 35; i++)
    taken += limit.take(DisplayCall::GetDisplayModeList);
  CHECK_EQ(taken, kDisplayLines);
  CHECK(limit.take(DisplayCall::GetDisplayModeList1)); // each call its own 20
  CHECK(limit.take(DisplayCall::SetGammaControl));
  for (int i = 0; i < 19; i++)
    CHECK(limit.take(DisplayCall::ResizeBuffers));
  CHECK(limit.take(DisplayCall::ResizeBuffers));  // the 20th
  CHECK(!limit.take(DisplayCall::ResizeBuffers)); // the 21st
}

void
TestScopes() {
  CHECK_EQ(t_display_depth, 0u);
  {
    DisplayCallScope outer; // ResizeBuffers1
    CHECK(outer.outer());
    {
      DisplayCallScope inner; // the ResizeBuffers it calls
      CHECK(!inner.outer());
    }
    DisplayCallScope second; // FindClosestMatchingMode1 reading the list
    CHECK(!second.outer());
  }
  CHECK_EQ(t_display_depth, 0u);
  DisplayCallScope later;
  CHECK(later.outer()); // a call after them is outer again

  CHECK(!t_display_internal);
  {
    InternalDisplayCall own;
    CHECK(t_display_internal);
    {
      InternalDisplayCall nested;
      CHECK(t_display_internal);
    }
    CHECK(t_display_internal);
  }
  CHECK(!t_display_internal);

  /* per thread: another thread's call is outer while this one runs */
  bool other_outer = false;
  std::thread([&] {
    DisplayCallScope scope;
    other_outer = scope.outer();
  }).join();
  CHECK(other_outer);
}

} // namespace

int
main() {
  TestLines();
  TestLimit();
  TestScopes();
  std::printf("test_display_log: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
