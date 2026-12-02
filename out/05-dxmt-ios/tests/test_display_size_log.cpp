// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 99 (dxgi/dxgi_display_log.hpp, dxmt/dxmt_layer_log.hpp): where a size the program
// uses comes from. The output's desktop line, the mode-list entries, the calling module, the
// factory's and the swap chain's creation lines with the DPI, the largest swap chain, the
// large-target line once per size, the layer-read line; the bind values against the MinGW-w64
// d3d11.h.

#include "test_common.hpp"

#define DXGI_DISPLAY_LOG_PURE 1
#include "dxgi_display_log.hpp"
#define DXMT_LAYER_LOG_PURE 1
#include "dxmt_layer_log.hpp"

/* the MinGW-w64 d3d11.h has an empty struct in an extern "C" block (CD3D11_DEFAULT), which clang
   warns about; that is the header's, not the code under test */
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wextern-c-compat"
#endif
#include <d3d11.h>
#ifdef __clang__
#pragma clang diagnostic pop
#endif

#include <atomic>
#include <string>
#include <thread>
#include <vector>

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
TestCaller() {
  CHECK_STR(ModuleSuffix(""), "");
  CHECK_STR(ModuleSuffix("game.exe"), " (from game.exe)");
  CHECK_STR(ModuleSuffix("engine.dll"), " (from engine.dll)");
  CHECK_STR(ModuleSuffix("d3d11.dll"), " (DXMT's own call, from d3d11.dll)");
  CHECK_STR(ModuleSuffix("D3D11.DLL"), " (DXMT's own call, from D3D11.DLL)");
  CHECK_STR(ModuleSuffix("dxgi.dll"), " (DXMT's own call, from dxgi.dll)");
  CHECK_STR(ModuleSuffix("d3d10core.dll"), " (DXMT's own call, from d3d10core.dll)");
  CHECK_STR(ModuleSuffix("d3d10.dll"), " (from d3d10.dll)"); // Wine's, not DXMT's
  /* item 96's lines are unchanged without a caller; the internal marker wins over a caller */
  CHECK_STR(DisplayLine(DisplayCall::SetFullscreenState, FullscreenArgs(true, false), 0, "now fullscreen", false),
            "[dxgi] IDXGISwapChain::SetFullscreenState(fullscreen, no output) -> S_OK, now fullscreen");
  CHECK_STR(DisplayLine(DisplayCall::SetFullscreenState, FullscreenArgs(false, false), 0, "now windowed", true,
                        "game.exe"),
            "[dxgi] IDXGISwapChain::SetFullscreenState(windowed, no output) -> S_OK, now windowed (DXMT's own call)");
}

void
TestOutputLines() {
  CHECK_STR(DisplayCallName(DisplayCall::GetDesc), "IDXGIOutput::GetDesc");
  CHECK_STR(DisplayCallName(DisplayCall::GetDesc1), "IDXGIOutput6::GetDesc1");
  CHECK_STR(DesktopText(0, 0, 1280, 720), "desktop 0,0 to 1280,720 (1280x720)");
  CHECK_STR(DesktopText(-1280, 0, 0, 720), "desktop -1280,0 to 0,720 (1280x720)");
  CHECK_STR(DisplayLine(DisplayCall::GetDesc, "", 0, DesktopText(0, 0, 1280, 720), false, "game.exe"),
            "[dxgi] IDXGIOutput::GetDesc() -> S_OK, desktop 0,0 to 1280,720 (1280x720) (from game.exe)");
  CHECK_STR(DisplayLine(DisplayCall::GetDesc1, "", 0, DesktopText(0, 0, 1280, 720), false, "d3d11.dll"),
            "[dxgi] IDXGIOutput6::GetDesc1() -> S_OK, desktop 0,0 to 1280,720 (1280x720) (DXMT's own call, from "
            "d3d11.dll)");
  CHECK_STR(DisplayLine(DisplayCall::GetDesc, "", int32_t(DXGI_ERROR_INVALID_CALL), "", false, "game.exe"),
            "[dxgi] IDXGIOutput::GetDesc() -> DXGI_ERROR_INVALID_CALL (from game.exe)");

  /* the mode list's entries */
  const ModeEntry three[] = {{640, 480, 60, 1}, {800, 600, 60, 1}, {1280, 720, 60, 1}};
  CHECK_STR(ModeEntriesText(three, 3), ": 640x480@60/1, 800x600@60/1, 1280x720@60/1");
  CHECK_STR(ModeEntriesText(three, 0), "");
  CHECK_STR(ModeEntriesText(nullptr, 3), "");
  CHECK_STR(ModeEntriesText(three, 1), ": 640x480@60/1");
  CHECK_STR(
      DisplayLine(
          DisplayCall::GetDisplayModeList, ModeListArgs("DXGI_FORMAT_R8G8B8A8_UNORM", 0, true, 8), 0,
          ModeCountText(3) + ModeEntriesText(three, 3), false, "game.exe"
      ),
      "[dxgi] IDXGIOutput::GetDisplayModeList(format DXGI_FORMAT_R8G8B8A8_UNORM, flags 0x00000000, room for 8 modes) "
      "-> S_OK, 3 modes: 640x480@60/1, 800x600@60/1, 1280x720@60/1 (from game.exe)"
  );
  std::vector<ModeEntry> many;
  for (uint32_t i = 0; i < 30; i++)
    many.push_back({640 + 16 * i, 480 + 9 * i, 60000, 1001});
  const std::string text = ModeEntriesText(many.data(), many.size());
  CHECK(text.find(": 640x480@60000/1001, 656x489@60000/1001") == 0);
  CHECK(text.find(std::to_string(640 + 16 * 23) + "x" + std::to_string(480 + 9 * 23) + "@") != std::string::npos);
  CHECK(text.find(std::to_string(640 + 16 * 24) + "x") == std::string::npos);
  CHECK(text.ends_with(", and 6 more"));
  many.resize(kModeEntries);
  CHECK(ModeEntriesText(many.data(), many.size()).find("more") == std::string::npos);
}

void
TestSwapChainLines() {
  CHECK_STR(DisplayCallName(DisplayCall::CreateSwapChain), "IDXGIFactory::CreateSwapChain");
  CHECK_STR(DisplayCallName(DisplayCall::CreateSwapChainForHwnd), "IDXGIFactory2::CreateSwapChainForHwnd");
  CHECK_STR(SwapChainAskArgs(0, 0, "DXGI_FORMAT_R8G8B8A8_UNORM", 2, true),
            "asked 0x0 (the window's client area) DXGI_FORMAT_R8G8B8A8_UNORM, 2 buffers, windowed");
  CHECK_STR(SwapChainAskArgs(3840, 0, "DXGI_FORMAT_R8G8B8A8_UNORM", 2, true),
            "asked 3840x0 (the window's client area) DXGI_FORMAT_R8G8B8A8_UNORM, 2 buffers, windowed");
  CHECK_STR(SwapChainAskArgs(3840, 2160, "DXGI_FORMAT_B8G8R8A8_UNORM", 1, false),
            "asked 3840x2160 DXGI_FORMAT_B8G8R8A8_UNORM, 1 buffer, fullscreen");
  CHECK_STR(
      DisplayLine(
          DisplayCall::CreateSwapChain, SwapChainAskArgs(1280, 720, "DXGI_FORMAT_R8G8B8A8_UNORM", 1, true), 0, "",
          false, "game.exe"
      ),
      "[dxgi] IDXGIFactory::CreateSwapChain(asked 1280x720 DXGI_FORMAT_R8G8B8A8_UNORM, 1 buffer, windowed) -> S_OK "
      "(from game.exe)"
  );

  /* the DPI */
  CHECK_STR(AwarenessName(-2), "not known");
  CHECK_STR(AwarenessName(-1), "invalid");
  CHECK_STR(AwarenessName(0), "unaware");
  CHECK_STR(AwarenessName(1), "system aware");
  CHECK_STR(AwarenessName(2), "per-monitor aware");
  CHECK_STR(AwarenessName(7), "awareness 7");
  CHECK_STR(DpiText(DpiView{}), "DPI system ?, window ?, screen DC ?, thread not known");
  CHECK_STR(DpiText(DpiView{96, 96, 96, 0}), "DPI system 96, window 96, screen DC 96, thread unaware");
  CHECK_STR(DpiText(DpiView{288, 288, 288, 2}), "DPI system 288, window 288, screen DC 288, thread per-monitor aware");

  SwapChainSizes s;
  s.number = 1;
  s.asked_width = 1280;
  s.asked_height = 720;
  s.made_width = 1280;
  s.made_height = 720;
  s.format = "DXGI_FORMAT_R8G8B8A8_UNORM";
  s.buffers = 2;
  s.windowed = true;
  s.screen_width = 1280;
  s.screen_height = 720;
  s.client_width = 1280;
  s.client_height = 720;
  s.dpi = DpiView{96, 96, 96, 0};
  CHECK_STR(SwapChainLine(s), "[dxgi] swap chain 1 created: description 1280x720, made 1280x720 "
                              "DXGI_FORMAT_R8G8B8A8_UNORM, 2 buffers, windowed; screen 1280x720, client area 1280x720; "
                              "DPI system 96, window 96, screen DC 96, thread unaware");
  s.number = 2;
  s.asked_width = 0;
  s.asked_height = 0;
  s.buffers = 1;
  s.windowed = false;
  s.client_width = 0;
  s.client_height = 0;
  s.dpi = DpiView{288, 0, 288, 1};
  CHECK_STR(SwapChainLine(s), "[dxgi] swap chain 2 created: description 0x0 (the window's client area), made 1280x720 "
                              "DXGI_FORMAT_R8G8B8A8_UNORM, 1 buffer, fullscreen; screen 1280x720, client area 0x0; "
                              "DPI system 288, window ?, screen DC 288, thread system aware");
}

void
TestExtent() {
  SwapChainExtent extent;
  CHECK(!extent.any());
  CHECK_EQ(extent.width(), 0u);
  extent.note(1280, 720);
  CHECK(extent.any());
  CHECK_EQ(extent.width(), 1280u);
  CHECK_EQ(extent.height(), 720u);
  extent.note(800, 1000); // each dimension's largest
  CHECK_EQ(extent.width(), 1280u);
  CHECK_EQ(extent.height(), 1000u);
  extent.note(640, 480); // smaller: no change
  CHECK_EQ(extent.width(), 1280u);
  CHECK_EQ(extent.height(), 1000u);

  SwapChainExtent shared;
  std::vector<std::thread> threads;
  for (uint32_t t = 0; t < 8; t++)
    threads.emplace_back([&shared, t] {
      for (uint32_t i = 0; i < 2000; i++)
        shared.note((i * 7 + t) % 3000, (i * 13 + t) % 2500);
    });
  for (auto &thread : threads)
    thread.join();
  CHECK_EQ(shared.width(), 2999u);
  CHECK_EQ(shared.height(), 2499u);
}

void
TestLargeTargets() {
  CHECK_EQ(kBindRenderTarget, uint32_t(D3D11_BIND_RENDER_TARGET));
  CHECK_EQ(kBindDepthStencil, uint32_t(D3D11_BIND_DEPTH_STENCIL));
  const uint32_t srv = D3D11_BIND_SHADER_RESOURCE;

  SwapChainExtent none;
  CHECK(IsLargeTarget(64, 64, kBindDepthStencil, none)); // before any swap chain, every target
  CHECK(!IsLargeTarget(4096, 4096, srv, none));          // not a target
  CHECK(!IsLargeTarget(4096, 4096, 0, none));

  SwapChainExtent extent;
  extent.note(1280, 720);
  CHECK(IsLargeTarget(3840, 2160, kBindDepthStencil, extent));
  CHECK(!IsLargeTarget(1280, 720, kBindDepthStencil, extent));
  CHECK(IsLargeTarget(1281, 720, kBindRenderTarget, extent));
  CHECK(IsLargeTarget(1280, 721, kBindRenderTarget | srv, extent));
  CHECK(!IsLargeTarget(640, 480, kBindRenderTarget | srv, extent));
  CHECK(!IsLargeTarget(3840, 2160, srv, extent));
  CHECK(IsLargeTarget(2048, 2048, kBindRenderTarget | srv, extent)); // a shadow map, say

  CHECK_STR(TargetBindText(kBindDepthStencil), "depth-stencil (bind 0x00000040)");
  CHECK_STR(TargetBindText(kBindRenderTarget | srv), "render target (bind 0x00000028)");
  CHECK_STR(TargetBindText(kBindRenderTarget | kBindDepthStencil), "render target, depth-stencil (bind 0x00000060)");

  TargetTexture depth{3840, 2160, 1, 1, 1, kBindDepthStencil, "DXGI_FORMAT_D24_UNORM_S8_UINT"};
  CHECK_STR(LargeTargetLine(depth, 0, extent, "game.exe"),
            "[d3d11] ID3D11Device::CreateTexture2D(3840x2160 DXGI_FORMAT_D24_UNORM_S8_UINT, depth-stencil (bind "
            "0x00000040), 1 mip, 1 layer, 1 sample) -> S_OK, larger than the largest swap chain so far (1280x720) "
            "(from game.exe)");
  CHECK_STR(LargeTargetLine(depth, 0, none, ""),
            "[d3d11] ID3D11Device::CreateTexture2D(3840x2160 DXGI_FORMAT_D24_UNORM_S8_UINT, depth-stencil (bind "
            "0x00000040), 1 mip, 1 layer, 1 sample) -> S_OK, no swap chain yet");
  TargetTexture color{2048, 2048, 12, 6, 4, kBindRenderTarget | srv, "DXGI_FORMAT_R16G16B16A16_FLOAT"};
  CHECK_STR(LargeTargetLine(color, int32_t(E_OUTOFMEMORY), extent, "engine.dll"),
            "[d3d11] ID3D11Device::CreateTexture2D(2048x2048 DXGI_FORMAT_R16G16B16A16_FLOAT, render target (bind "
            "0x00000028), 12 mips, 6 layers, 4 samples) -> E_OUTOFMEMORY, larger than the largest swap chain so far "
            "(1280x720) (from engine.dll)");

  /* once per size */
  SizeOnce once;
  CHECK(once.first(3840, 2160));
  CHECK(!once.first(3840, 2160));
  CHECK(once.first(2160, 3840));
  CHECK(!once.first(2160, 3840));
  SizeOnce capped(3);
  CHECK(capped.first(1, 1));
  CHECK(capped.first(2, 2));
  CHECK(capped.first(3, 3));
  CHECK(!capped.first(4, 4)); // past the cap
  CHECK(!capped.first(1, 1));
  CHECK_EQ(SizeOnce().first(5, 5), true); // default cap kDisplayLines
  SizeOnce full;
  unsigned taken = 0;
  for (uint32_t i = 0; i < 2 * kDisplayLines; i++)
    taken += full.first(i, i) ? 1 : 0;
  CHECK_EQ(taken, kDisplayLines);

  SizeOnce raced;
  std::atomic<unsigned> firsts{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; t++)
    threads.emplace_back([&] {
      for (int i = 0; i < 100; i++)
        if (raced.first(3840, 2160))
          firsts++;
    });
  for (auto &thread : threads)
    thread.join();
  CHECK_EQ(firsts.load(), 1u);
}

const void *g_inner_seen = nullptr;

void
Inner(const void *address) {
  OuterCaller caller(address);
  g_inner_seen = OuterCaller::get();
}

void
TestOuterCaller() {
  int a = 0, b = 0, c = 0;
  CHECK(OuterCaller::get() == nullptr);
  {
    OuterCaller outer(&a);
    CHECK(OuterCaller::get() == &a);
    {
      OuterCaller middle(&b); // D3D11's CreateTexture2D inside D3D10's
      CHECK(OuterCaller::get() == &a);
      Inner(&c); // CreateTexture2D1 inside both
      CHECK(g_inner_seen == &a);
    }
    CHECK(OuterCaller::get() == &a);
  }
  CHECK(OuterCaller::get() == nullptr);
  Inner(&c);
  CHECK(g_inner_seen == &c);
  CHECK(OuterCaller::get() == nullptr);

  /* per thread */
  OuterCaller here(&a);
  const void *seen = &a;
  std::thread([&] { seen = OuterCaller::get(); }).join();
  CHECK(seen == nullptr);
}

void
TestLimits() {
  DisplayCallLimit limit;
  for (unsigned i = 0; i < kDisplayLines; i++)
    CHECK(limit.take(DisplayCall::GetDesc));
  CHECK(!limit.take(DisplayCall::GetDesc));
  CHECK(limit.take(DisplayCall::GetDesc1)); // each kind its own
  CHECK(limit.take(DisplayCall::SwapChainCreated));
  CHECK(limit.take(DisplayCall::LargeTarget));
  CHECK(limit.take(DisplayCall::CreateSwapChain));
  CHECK(limit.take(DisplayCall::GetDisplayModeList));
}

void
TestLayerLine() {
  using namespace dxmt::layerlog;
  CHECK_STR(ScaleText(3), "3");
  CHECK_STR(ScaleText(2.5), "2.5");
  CHECK_STR(ScaleText(1), "1");
  CHECK_STR(LayerReadLine("the presenter's creation", 3840, 2160, 3),
            "[dxmt] layer size read at the presenter's creation: drawable 3840x2160, contents scale 3 (1280x720 "
            "points)");
  CHECK_STR(LayerReadLine("the presenter's creation", 1280, 720, 1),
            "[dxmt] layer size read at the presenter's creation: drawable 1280x720, contents scale 1 (1280x720 "
            "points)");
  CHECK_STR(LayerReadLine("x", 2560, 1440, 2.5),
            "[dxmt] layer size read at x: drawable 2560x1440, contents scale 2.5 (1024x576 points)");
  CHECK_STR(LayerReadLine("x", 0, 0, 3), "[dxmt] layer size read at x: drawable 0x0, contents scale 3 (no drawable "
                                         "size)");
  CHECK_STR(LayerReadLine("x", 3840, 2160, 0), "[dxmt] layer size read at x: drawable 3840x2160, contents scale 0");
  CHECK_STR(LayerReadLine("x", 2531.6, 1170.4, 3), "[dxmt] layer size read at x: drawable 2532x1170, contents scale "
                                                   "3 (844x390 points)");
  LayerLineLimit limit;
  for (unsigned i = 0; i < kLayerLines; i++)
    CHECK(limit.take());
  CHECK(!limit.take());
}

} // namespace

int
main() {
  TestCaller();
  TestOutputLines();
  TestSwapChainLines();
  TestExtent();
  TestLargeTargets();
  TestOuterCaller();
  TestLimits();
  TestLayerLine();
  std::printf("test_display_size_log: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
