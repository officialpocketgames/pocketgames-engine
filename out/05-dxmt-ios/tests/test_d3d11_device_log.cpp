// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 95 (d3d11/d3d11_device_log.hpp, d3d11/d3d11_iid_names.hpp): the device numbers and
// the detail of the "Using feature level" line, the create flags against d3d11.h, the
// QueryInterface miss line with a known and an unknown interface, the handle and
// CheckFeatureSupport lines, and the once-per-kind limits. Built with this tree's native
// MinGW-w64 headers, so the IIDs are the headers' own.

#include "test_common.hpp"

#include "d3d11_device_log.hpp"
/* the MinGW-w64 d3d11.h has an empty struct in an extern "C" block (CD3D11_DEFAULT), which clang
   warns about; that is the header's, not the code under test */
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wextern-c-compat"
#endif
#include "d3d11_iid_names.hpp"
#ifdef __clang__
#pragma clang diagnostic pop
#endif

#include <algorithm>
#include <atomic>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace dxmt::d11log;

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

/* IidName, "(null)" when it gives none */
std::string
Name(const GUID &iid) {
  const char *name = IidName(iid);
  return name ? name : "(null)";
}

void
TestNumbersAndDetail() {
  std::atomic<unsigned> counter{0};
  CHECK_EQ(NextDeviceNumber(counter), 1u);
  CHECK_EQ(NextDeviceNumber(counter), 2u);
  CHECK_EQ(NextDeviceNumber(counter), 3u);
  CHECK_STR(DeviceTag(2), "device 2");
  CHECK_STR(DeviceTag(0), "device ?");

  /* the create flags' names against d3d11.h */
  const struct {
    uint32_t value;
    const char *name;
  } expect[] = {
      {D3D11_CREATE_DEVICE_SINGLETHREADED, "SINGLETHREADED"},
      {D3D11_CREATE_DEVICE_DEBUG, "DEBUG"},
      {D3D11_CREATE_DEVICE_SWITCH_TO_REF, "SWITCH_TO_REF"},
      {D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS, "PREVENT_INTERNAL_THREADING_OPTIMIZATIONS"},
      {D3D11_CREATE_DEVICE_BGRA_SUPPORT, "BGRA_SUPPORT"},
      {D3D11_CREATE_DEVICE_DEBUGGABLE, "DEBUGGABLE"},
      {D3D11_CREATE_DEVICE_PREVENT_ALTERING_LAYER_SETTINGS_FROM_REGISTRY,
       "PREVENT_ALTERING_LAYER_SETTINGS_FROM_REGISTRY"},
      {D3D11_CREATE_DEVICE_DISABLE_GPU_TIMEOUT, "DISABLE_GPU_TIMEOUT"},
      {D3D11_CREATE_DEVICE_VIDEO_SUPPORT, "VIDEO_SUPPORT"},
  };
  CHECK_EQ(sizeof(kCreateFlagNames) / sizeof(kCreateFlagNames[0]), sizeof(expect) / sizeof(expect[0]));
  for (size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
    CHECK_EQ(kCreateFlagNames[i].flag, expect[i].value);
    CHECK_STR(kCreateFlagNames[i].name, expect[i].name);
  }
  CHECK_STR(CreateFlagsText(D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT),
            "0x00000820 (BGRA_SUPPORT|VIDEO_SUPPORT)");
  CHECK_STR(CreateFlagsText(0), "0x00000000 (none)");
  CHECK_STR(CreateFlagsText(D3D11_CREATE_DEVICE_SINGLETHREADED | 0x10000u), "0x00010001 (SINGLETHREADED|0x00010000)");
  CHECK_STR(ThreadText(0x88), "0088");
  CHECK_STR(ThreadText(0x1a2b3), "1a2b3");

  /* the end of each device's "Using feature level" line */
  CHECK_STR(DeviceDetail(2, 0x88, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, 0, 0xd0a5),
            " (device 2, thread 0088, flags 0x00000820 (BGRA_SUPPORT|VIDEO_SUPPORT), adapter LUID 00000000:0000d0a5)");
  CHECK_STR(DeviceDetail(1, 0x7c, 0, 0x1, 0x2), " (device 1, thread 007c, flags 0x00000000 (none), adapter LUID "
                                                "00000001:00000002)");
}

void
TestQueryMissLines() {
  /* a known interface: its name and the header's IID */
  const GUID video = __uuidof(ID3D11VideoDevice);
  CHECK_STR(Name(video), "ID3D11VideoDevice");
  CHECK_STR(GuidText(GuidOf(video)), "{10ec4d5b-975a-4689-b9e4-d0aac30fe333}");
  CHECK_STR(QueryMissText("the device", 2, video), "[d3d11] QueryInterface on the device (device 2): E_NOINTERFACE "
                                                   "for ID3D11VideoDevice {10ec4d5b-975a-4689-b9e4-d0aac30fe333}");
  CHECK_STR(Name(__uuidof(IDXGIKeyedMutex)), "IDXGIKeyedMutex");
  CHECK_STR(Name(__uuidof(IDXGIResource1)), "IDXGIResource1");
  CHECK_STR(Name(__uuidof(ID3D11Device5)), "ID3D11Device5");
  CHECK_STR(Name(__uuidof(ID3D11VideoContext)), "ID3D11VideoContext");
  /* ID3D10Multithread and ID3D11Multithread are one IID in the headers: one name for both */
  CHECK(__uuidof(ID3D10Multithread) == __uuidof(ID3D11Multithread));
  CHECK_STR(Name(__uuidof(ID3D10Multithread)), "ID3D11Multithread (also ID3D10Multithread)");

  /* an interface not in the table */
  GUID unknown = {0x12345678, 0x9abc, 0xdef0, {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08}};
  CHECK(IidName(unknown) == nullptr);
  CHECK_STR(QueryMissText("tex2d", 1, unknown), "[d3d11] QueryInterface on tex2d (device 1): E_NOINTERFACE for an "
                                                "interface DXMT doesn't name {12345678-9abc-def0-0102-030405060708}");

  /* every name in the table answers to its own IID, and no two entries share one */
  const GUID all[] = {
      __uuidof(IUnknown),           __uuidof(IDXGIObject),          __uuidof(IDXGIDeviceSubObject),
      __uuidof(IDXGIKeyedMutex),    __uuidof(IDXGIResource),        __uuidof(IDXGIResource1),
      __uuidof(IDXGISurface),       __uuidof(IDXGISurface1),        __uuidof(IDXGISurface2),
      __uuidof(IDXGIDevice),        __uuidof(IDXGIDevice1),         __uuidof(IDXGIDevice2),
      __uuidof(IDXGIDevice3),       __uuidof(IDXGIDevice4),         __uuidof(ID3D11Device),
      __uuidof(ID3D11Device1),      __uuidof(ID3D11Device2),        __uuidof(ID3D11Device3),
      __uuidof(ID3D11Device4),      __uuidof(ID3D11Device5),        __uuidof(ID3D11DeviceChild),
      __uuidof(ID3D11DeviceContext), __uuidof(ID3D11DeviceContext1), __uuidof(ID3D11DeviceContext2),
      __uuidof(ID3D11DeviceContext3), __uuidof(ID3D11DeviceContext4), __uuidof(ID3D11VideoDevice),
      __uuidof(ID3D11VideoDevice1), __uuidof(ID3D11VideoContext),   __uuidof(ID3D11VideoContext1),
      __uuidof(ID3D11VideoContext2), __uuidof(ID3D11VideoDecoder),  __uuidof(ID3D11VideoProcessor),
      __uuidof(ID3D11Multithread),  __uuidof(ID3D10Device),         __uuidof(ID3D10Device1),
      __uuidof(ID3D10Texture2D),    __uuidof(ID3D11Resource),       __uuidof(ID3D11Buffer),
      __uuidof(ID3D11Texture1D),    __uuidof(ID3D11Texture2D),      __uuidof(ID3D11Texture2D1),
      __uuidof(ID3D11Texture3D),    __uuidof(ID3D11Fence),          __uuidof(ID3DDeviceContextState),
      __uuidof(ID3D11Debug),        __uuidof(ID3D11InfoQueue),
  };
  std::set<std::string> names, guids;
  for (const GUID &g : all) {
    const char *name = IidName(g);
    CHECK(name != nullptr);
    if (name)
      names.insert(name);
    guids.insert(GuidText(GuidOf(g)));
  }
  const size_t count = sizeof(all) / sizeof(all[0]);
  CHECK_EQ(names.size(), count);
  CHECK_EQ(guids.size(), count);
}

void
TestHandleAndFeatureLines() {
  CHECK_STR(HandleLine("IDXGIResource::GetSharedHandle", 2, 0, 0x40000042, "tex2d 1920x1080 format 87 misc 0x00000002"),
            "[d3d11] IDXGIResource::GetSharedHandle on device 2 -> S_OK, handle 0x40000042; tex2d 1920x1080 format "
            "87 misc 0x00000002");
  CHECK_STR(HandleLine("IDXGIResource1::CreateSharedHandle", 1, int32_t(0x80070057u), 0, "tex2d"),
            "[d3d11] IDXGIResource1::CreateSharedHandle on device 1 -> E_INVALIDARG; tex2d");
  CHECK_STR(ResultName(int32_t(0x887A0004u)), "DXGI_ERROR_UNSUPPORTED");
  CHECK_STR(ResultName(int32_t(0x88760001u)), "0x88760001");

  /* the feature names against d3d11.h */
  CHECK_STR(FeatureName(D3D11_FEATURE_THREADING), "THREADING");
  CHECK_STR(FeatureName(D3D11_FEATURE_FORMAT_SUPPORT2), "FORMAT_SUPPORT2");
  CHECK_STR(FeatureName(D3D11_FEATURE_D3D11_OPTIONS), "D3D11_OPTIONS");
  CHECK_STR(FeatureName(D3D11_FEATURE_ARCHITECTURE_INFO), "ARCHITECTURE_INFO");
  CHECK_STR(FeatureName(D3D11_FEATURE_D3D9_SIMPLE_INSTANCING_SUPPORT), "D3D9_SIMPLE_INSTANCING_SUPPORT");
  CHECK_STR(FeatureName(D3D11_FEATURE_D3D11_OPTIONS2), "D3D11_OPTIONS2");
  CHECK_STR(FeatureName(D3D11_FEATURE_SHADER_CACHE), "SHADER_CACHE");
  CHECK_STR(FeatureName(D3D11_FEATURE_D3D11_OPTIONS5), "D3D11_OPTIONS5");
  CHECK_STR(FeatureName(77), "feature 77");

  /* the answer as the call left it */
  D3D11_FEATURE_DATA_THREADING threading = {TRUE, FALSE};
  CHECK_STR(FeatureLine(1, D3D11_FEATURE_THREADING, 0, &threading, sizeof(threading)),
            "[d3d11] CheckFeatureSupport(THREADING, 8 bytes) on device 1 -> S_OK: 00000001 00000000");
  D3D11_FEATURE_DATA_FORMAT_SUPPORT format = {DXGI_FORMAT_NV12, 0};
  CHECK_STR(FeatureLine(2, D3D11_FEATURE_FORMAT_SUPPORT, int32_t(0x80004005u), &format, sizeof(format)),
            "[d3d11] CheckFeatureSupport(FORMAT_SUPPORT, 8 bytes) on device 2 -> E_FAIL: 00000067 00000000");
  const uint8_t odd[6] = {1, 2, 3, 4, 5, 6};
  CHECK_STR(FeatureLine(1, 99, 0, odd, sizeof(odd)),
            "[d3d11] CheckFeatureSupport(feature 99, 6 bytes) on device 1 -> S_OK: 04030201 05 06");
  CHECK_STR(FeatureLine(1, D3D11_FEATURE_DOUBLES, int32_t(0x80070057u), nullptr, 4),
            "[d3d11] CheckFeatureSupport(DOUBLES, 4 bytes) on device 1 -> E_INVALIDARG: no data");
  uint8_t big[80] = {};
  const std::string long_line = FeatureLine(1, D3D11_FEATURE_D3D11_OPTIONS, 0, big, sizeof(big));
  CHECK(long_line.size() > 4 && long_line.compare(long_line.size() - 4, 4, " ...") == 0); // 64 bytes shown
  CHECK_EQ(std::count(long_line.begin(), long_line.end(), ' '), 8 + 16 + 1);
}

void
TestFirstLines() {
  FirstLines lines;
  unsigned taken = 0;
  for (int i = 0; i < 30; i++)
    taken += lines.take(Kind::GetSharedHandle);
  CHECK_EQ(taken, kFirstLines);
  CHECK(lines.take(Kind::CreateSharedHandle)); // each kind has its own 20
  CHECK(lines.take(Kind::FeatureSupport));

  /* QueryInterface misses: once per key, the key's first among the kind's 20 */
  CHECK(lines.takeDistinct(Kind::QueryMiss, "tex2d\n2\n{a}"));
  CHECK(!lines.takeDistinct(Kind::QueryMiss, "tex2d\n2\n{a}")); // the same miss again
  CHECK(lines.takeDistinct(Kind::QueryMiss, "tex2d\n1\n{a}"));  // another device
  CHECK(lines.takeDistinct(Kind::QueryMiss, "the device\n2\n{a}"));
  for (int i = 0; i < 40; i++)
    lines.takeDistinct(Kind::QueryMiss, "key " + std::to_string(i));
  CHECK_EQ(lines.seen(Kind::QueryMiss), kFirstLines);
  CHECK(!lines.takeDistinct(Kind::QueryMiss, "a new key after the 20"));

  /* from several threads: exactly 20 in all */
  FirstLines shared;
  std::atomic<unsigned> yes{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; t++)
    threads.emplace_back([&] {
      for (int i = 0; i < 50; i++)
        yes += shared.take(Kind::Kmt);
    });
  for (auto &th : threads)
    th.join();
  CHECK_EQ(yes.load(), kFirstLines);
}

} // namespace

int
main() {
  TestNumbersAndDetail();
  TestQueryMissLines();
  TestHandleAndFeatureLines();
  TestFirstLines();
  std::printf("test_d3d11_device_log: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
