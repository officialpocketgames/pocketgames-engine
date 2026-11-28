// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 95: see where a video frame stops between two devices. A game with two Direct3D 11
// devices (one presents, one decodes) never hands its frames over, and the call that fails isn't
// logged. So:
// - each device has a number per process (device 1, device 2, ...), given in its "Using feature
//   level" line with the creating thread, the create flags and the adapter's LUID (DeviceDetail),
//   and in the shared-texture lines and the per-device work lines;
// - the first kFirstLines results per process of each kind below are logged (FirstLines):
//   IDXGIResource::GetSharedHandle, IDXGIResource1::CreateSharedHandle, the sharing paths'
//   D3DKMT calls, a QueryInterface on a resource, a device or a context that answers
//   E_NOINTERFACE (QueryMissLine, with the interface's name where known), and CheckFeatureSupport
//   with its answer (FeatureLine).
//
// Pure: no Windows types, so tests/test_d3d11_device_log.cpp builds it as it is. The numbers are
// Microsoft's d3d11.h and d3dcommon.h (the test checks them against the MinGW-w64 copies).

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

namespace dxmt::d11log {

constexpr unsigned kFirstLines = 20;

/* The kinds limited to their first kFirstLines lines per process. */
enum class Kind : unsigned { GetSharedHandle, CreateSharedHandle, Kmt, QueryMiss, FeatureSupport, Count };

/* Per kind: true for its first kFirstLines takes. takeDistinct counts only a key not seen before
   (a QueryInterface miss: the object, the device and the interface), so a miss repeated every
   frame takes one line, not all of them. Thread-safe. */
class FirstLines {
public:
  bool
  take(Kind kind) {
    return seen_[unsigned(kind)].fetch_add(1, std::memory_order_relaxed) < kFirstLines;
  }

  bool
  takeDistinct(Kind kind, const std::string &key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (seen_[unsigned(kind)].load(std::memory_order_relaxed) >= kFirstLines)
      return false;
    if (!keys_.insert(std::to_string(unsigned(kind)) + "\n" + key).second)
      return false;
    seen_[unsigned(kind)].fetch_add(1, std::memory_order_relaxed);
    return true;
  }

  unsigned
  seen(Kind kind) const {
    return seen_[unsigned(kind)].load(std::memory_order_relaxed);
  }

private:
  std::atomic<unsigned> seen_[unsigned(Kind::Count)] = {};
  std::mutex mutex_;
  std::unordered_set<std::string> keys_;
};

/* The next device's number: 1, 2, ... (per process, the counter being the caller's). */
inline unsigned
NextDeviceNumber(std::atomic<unsigned> &counter) {
  return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

/* "device 2"; "device ?" for 0 (a number not given) */
inline std::string
DeviceTag(unsigned number) {
  return number ? "device " + std::to_string(number) : std::string("device ?");
}

inline std::string
Hex32(uint32_t value) {
  char text[16];
  std::snprintf(text, sizeof(text), "0x%08x", value);
  return text;
}

struct FlagName {
  uint32_t flag;
  const char *name;
};

/* D3D11_CREATE_DEVICE_FLAG, without the prefix */
constexpr FlagName kCreateFlagNames[] = {
    {0x1, "SINGLETHREADED"},
    {0x2, "DEBUG"},
    {0x4, "SWITCH_TO_REF"},
    {0x8, "PREVENT_INTERNAL_THREADING_OPTIMIZATIONS"},
    {0x20, "BGRA_SUPPORT"},
    {0x40, "DEBUGGABLE"},
    {0x80, "PREVENT_ALTERING_LAYER_SETTINGS_FROM_REGISTRY"},
    {0x100, "DISABLE_GPU_TIMEOUT"},
    {0x800, "VIDEO_SUPPORT"},
};

/* "0x00000820 (BGRA_SUPPORT|VIDEO_SUPPORT)"; "0x00000000 (none)"; bits without a name in hex */
inline std::string
CreateFlagsText(uint32_t flags) {
  std::string names;
  uint32_t left = flags;
  for (const FlagName &f : kCreateFlagNames) {
    if (!(flags & f.flag))
      continue;
    names += names.empty() ? "" : "|";
    names += f.name;
    left &= ~f.flag;
  }
  if (left) {
    names += names.empty() ? "" : "|";
    names += Hex32(left);
  }
  return Hex32(flags) + " (" + (names.empty() ? std::string("none") : names) + ")";
}

/* A Windows thread id as Wine writes it: "0088" */
inline std::string
ThreadText(uint32_t thread) {
  char text[16];
  std::snprintf(text, sizeof(text), "%04x", thread);
  return text;
}

/* " (device 2, thread 0088, flags 0x00000820 (BGRA_SUPPORT|VIDEO_SUPPORT), adapter LUID
   00000000:0000d0a5)", for the end of the "Using feature level" line */
inline std::string
DeviceDetail(unsigned number, uint32_t thread, uint32_t flags, uint32_t luid_high, uint32_t luid_low) {
  char luid[24];
  std::snprintf(luid, sizeof(luid), "%08x:%08x", luid_high, luid_low);
  return " (" + DeviceTag(number) + ", thread " + ThreadText(thread) + ", flags " + CreateFlagsText(flags) +
         ", adapter LUID " + luid + ")";
}

/* The results these lines give: S_OK, the usual failures by name, anything else in hex */
inline std::string
ResultName(int32_t hr) {
  switch (uint32_t(hr)) {
  case 0x00000000u: return "S_OK";
  case 0x00000001u: return "S_FALSE";
  case 0x80004001u: return "E_NOTIMPL";
  case 0x80004002u: return "E_NOINTERFACE";
  case 0x80004003u: return "E_POINTER";
  case 0x80004005u: return "E_FAIL";
  case 0x80070005u: return "E_ACCESSDENIED";
  case 0x8007000Eu: return "E_OUTOFMEMORY";
  case 0x80070057u: return "E_INVALIDARG";
  case 0x887A0001u: return "DXGI_ERROR_INVALID_CALL";
  case 0x887A0002u: return "DXGI_ERROR_NOT_FOUND";
  case 0x887A0004u: return "DXGI_ERROR_UNSUPPORTED";
  default: return Hex32(uint32_t(hr));
  }
}

/* A GUID's fields, copied by the caller */
struct Guid {
  uint32_t data1 = 0;
  uint16_t data2 = 0, data3 = 0;
  uint8_t data4[8] = {};
};

/* "{10ec4d5b-975a-4689-b9e4-d0aac30fe333}" */
inline std::string
GuidText(const Guid &g) {
  char text[48];
  std::snprintf(text, sizeof(text), "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", g.data1, g.data2, g.data3,
                g.data4[0], g.data4[1], g.data4[2], g.data4[3], g.data4[4], g.data4[5], g.data4[6], g.data4[7]);
  return text;
}

/* "[d3d11] QueryInterface on <object> (device 2): E_NOINTERFACE for ID3D10Multithread {...}";
   `iid_name` null: "for an interface DXMT doesn't name {...}". `object` is "the device", "the
   immediate context", "Texture2D", ... */
inline std::string
QueryMissLine(const char *object, unsigned device, const char *iid_name, const Guid &iid) {
  return std::string("[d3d11] QueryInterface on ") + object + " (" + DeviceTag(device) + "): E_NOINTERFACE for " +
         (iid_name ? std::string(iid_name) : std::string("an interface DXMT doesn't name")) + " " + GuidText(iid);
}

/* "[d3d11] IDXGIResource::GetSharedHandle on device 2 -> S_OK, handle 0x40000042; <resource>" */
inline std::string
HandleLine(const char *call, unsigned device, int32_t hr, uint64_t handle, const std::string &resource) {
  char text[24];
  std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(handle));
  std::string line = std::string("[d3d11] ") + call + " on " + DeviceTag(device) + " -> " + ResultName(hr);
  if (hr >= 0)
    line += std::string(", handle ") + text;
  return line + "; " + resource;
}

/* D3D11_FEATURE, without the prefix */
inline std::string
FeatureName(uint32_t feature) {
  static const char *const names[] = {
      "THREADING",
      "DOUBLES",
      "FORMAT_SUPPORT",
      "FORMAT_SUPPORT2",
      "D3D10_X_HARDWARE_OPTIONS",
      "D3D11_OPTIONS",
      "ARCHITECTURE_INFO",
      "D3D9_OPTIONS",
      "SHADER_MIN_PRECISION_SUPPORT",
      "D3D9_SHADOW_SUPPORT",
      "D3D11_OPTIONS1",
      "D3D9_SIMPLE_INSTANCING_SUPPORT",
      "MARKER_SUPPORT",
      "D3D9_OPTIONS1",
      "D3D11_OPTIONS2",
      "D3D11_OPTIONS3",
      "GPU_VIRTUAL_ADDRESS_SUPPORT",
      "D3D11_OPTIONS4",
      "SHADER_CACHE",
      "D3D11_OPTIONS5",
      "DISPLAYABLE",
  };
  if (feature < sizeof(names) / sizeof(names[0]))
    return names[feature];
  return "feature " + std::to_string(feature);
}

constexpr size_t kFeatureBytesShown = 64;

/* "[d3d11] CheckFeatureSupport(D3D11_OPTIONS, 56 bytes) on device 2 -> S_OK: 00000001 00000000 ..."
   The answer (the struct as the call left it, in and out fields alike) as 32-bit words, up to
   kFeatureBytesShown bytes, a partial last word as bytes; "no data" without a pointer. */
inline std::string
FeatureLine(unsigned device, uint32_t feature, int32_t hr, const void *data, size_t size) {
  std::string line = "[d3d11] CheckFeatureSupport(" + FeatureName(feature) + ", " + std::to_string(size) +
                     " bytes) on " + DeviceTag(device) + " -> " + ResultName(hr) + ":";
  if (!data || !size)
    return line + " no data";
  const size_t shown = size < kFeatureBytesShown ? size : kFeatureBytesShown;
  const auto *bytes = static_cast<const uint8_t *>(data);
  size_t i = 0;
  for (; i + 4 <= shown; i += 4) {
    uint32_t word;
    std::memcpy(&word, bytes + i, 4);
    char text[16];
    std::snprintf(text, sizeof(text), " %08x", word);
    line += text;
  }
  for (; i < shown; i++) {
    char text[8];
    std::snprintf(text, sizeof(text), " %02x", bytes[i]);
    line += text;
  }
  if (shown < size)
    line += " ...";
  return line;
}

/* d3d11_device_log.cpp: the process's FirstLines, written through the logger. Declared here,
   defined there (the host test uses only the pure parts above). */
FirstLines &ProcessFirstLines();
void Write(bool warn, const std::string &line);

/* The line `make()` builds, when it is among its kind's first kFirstLines. */
template <typename Make>
void
NoteFirst(Kind kind, bool warn, Make &&make) {
  if (ProcessFirstLines().take(kind))
    Write(warn, make());
}

} // namespace dxmt::d11log
