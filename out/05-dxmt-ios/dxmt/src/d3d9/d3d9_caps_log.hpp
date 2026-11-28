// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 11: what the frontend answered that may decide a game's shader path. A
// game that picks its shader set at start from our answers says nothing when one of them makes
// it leave a type out; these lines show the answers.
// - CheckLog: every distinct CheckDeviceFormat, CheckDeviceMultiSampleType,
//   CheckDepthStencilMatch and CheckDeviceFormatConversion answer other than D3D_OK, once each
//   and in full for the first kCheckLines:
//     [d3d9] IDirect3D9::CheckDeviceFormat -> D3DERR_NOTAVAILABLE; usage 0x00000001 (RENDERTARGET),
//     texture, format R32F, adapter format X8R8G8B8
//   After them every such answer is counted. Every 10 s while any came, one line:
//     [d3d9] capability checks: <n> more non-OK answers, <d> not seen before (last new: <…>)
// - CapsLines: once per process, at the first GetDeviceCaps, the caps that decide a shader path.
// - ShaderCounts: the shaders created, by version token, every 10 s while it changes:
//     [d3d9] shaders created: vs_3_0 <n>, ps_3_0 <n>, vs_2_0 <n>, …
// Spec 07 clarification 14: a game's 900 multisample probes a second took all 20 lines, and OK
// answers weren't logged, so the deciding answer stayed hidden. Now:
// - MultiSampleLog: CheckDeviceMultiSampleType's answers, one line per format with the sample
//   counts answered OK and refused, written 1 s after its answers stop growing (again if they
//   grow);
// - FormatAnswerLog: every distinct CheckDeviceFormat answer once, OK included, up to
//   kFormatLines, then counted every 10 s;
// - CheckLog keeps CheckDepthStencilMatch, CheckDeviceFormatConversion and a non-HAL device
//   type's multisample answers;
// - CapsLines also gives PrimitiveMiscCaps, DevCaps2, TextureFilterCaps and
//   VertexTextureFilterCaps; TextureMemLine the first GetAvailableTextureMem answer.
//
// Pure: no Windows types (CapsOf copies D3DCAPS9's fields by name), so the host test
// (tests/test_d3d9_caps_log.cpp) builds it as it is. The values are Microsoft's d3d9types.h and
// d3d9caps.h (the test checks them against the MinGW-w64 copies in this tree).

#pragma once

#include "d3d9_fail_log.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dxmt::d9caps {

constexpr unsigned kCheckLines = 20;
constexpr size_t kCheckKeys = 4096; // distinct answers remembered; past it a repeat looks new
constexpr size_t kShaderTokens = 32; // distinct version tokens counted apart; past it "other"
constexpr uint64_t kPeriodNs = 10'000'000'000ull;

constexpr uint32_t kNoAutogen = 0x0876086Fu; /* D3DOK_NOAUTOGEN: MAKE_D3DSTATUS(2159) */

struct BitName {
  uint32_t bit;
  const char *name;
};

/* D3DUSAGE_* */
constexpr BitName kUsageNames[] = {
    {0x00000001, "RENDERTARGET"},
    {0x00000002, "DEPTHSTENCIL"},
    {0x00000008, "WRITEONLY"},
    {0x00000010, "SOFTWAREPROCESSING"},
    {0x00000020, "DONOTCLIP"},
    {0x00000040, "POINTS"},
    {0x00000080, "RTPATCHES"},
    {0x00000100, "NPATCHES"},
    {0x00000200, "DYNAMIC"},
    {0x00000400, "AUTOGENMIPMAP"},
    {0x00000800, "RESTRICTED_CONTENT"},
    {0x00001000, "RESTRICT_SHARED_RESOURCE_DRIVER"},
    {0x00002000, "RESTRICT_SHARED_RESOURCE"},
    {0x00004000, "DMAP"},
    {0x00008000, "QUERY_LEGACYBUMPMAP"},
    {0x00010000, "QUERY_SRGBREAD"},
    {0x00020000, "QUERY_FILTER"},
    {0x00040000, "QUERY_SRGBWRITE"},
    {0x00080000, "QUERY_POSTPIXELSHADER_BLENDING"},
    {0x00100000, "QUERY_VERTEXTEXTURE"},
    {0x00200000, "QUERY_WRAPANDMIP"},
    {0x00800000, "NONSECURE"},
    {0x10000000, "TEXTAPI"},
};

/* D3DPTEXTURECAPS_* */
constexpr BitName kTextureCapsNames[] = {
    {0x00000001, "PERSPECTIVE"},
    {0x00000002, "POW2"},
    {0x00000004, "ALPHA"},
    {0x00000020, "SQUAREONLY"},
    {0x00000040, "TEXREPEATNOTSCALEDBYSIZE"},
    {0x00000080, "ALPHAPALETTE"},
    {0x00000100, "NONPOW2CONDITIONAL"},
    {0x00000400, "PROJECTED"},
    {0x00000800, "CUBEMAP"},
    {0x00002000, "VOLUMEMAP"},
    {0x00004000, "MIPMAP"},
    {0x00008000, "MIPVOLUMEMAP"},
    {0x00010000, "MIPCUBEMAP"},
    {0x00020000, "CUBEMAP_POW2"},
    {0x00040000, "VOLUMEMAP_POW2"},
    {0x00200000, "NOPROJECTEDBUMPENV"},
};

/* D3DPRASTERCAPS_* */
constexpr BitName kRasterCapsNames[] = {
    {0x00000001, "DITHER"},
    {0x00000010, "ZTEST"},
    {0x00000080, "FOGVERTEX"},
    {0x00000100, "FOGTABLE"},
    {0x00002000, "MIPMAPLODBIAS"},
    {0x00008000, "ZBUFFERLESSHSR"},
    {0x00010000, "FOGRANGE"},
    {0x00020000, "ANISOTROPY"},
    {0x00040000, "WBUFFER"},
    {0x00100000, "WFOG"},
    {0x00200000, "ZFOG"},
    {0x00400000, "COLORPERSPECTIVE"},
    {0x01000000, "SCISSORTEST"},
    {0x02000000, "SLOPESCALEDEPTHBIAS"},
    {0x04000000, "DEPTHBIAS"},
    {0x08000000, "MULTISAMPLE_TOGGLE"},
};

/* D3DDTCAPS_* */
constexpr BitName kDeclTypeNames[] = {
    {0x00000001, "UBYTE4"},  {0x00000002, "UBYTE4N"},  {0x00000004, "SHORT2N"},   {0x00000008, "SHORT4N"},
    {0x00000010, "USHORT2N"}, {0x00000020, "USHORT4N"}, {0x00000040, "UDEC3"},     {0x00000080, "DEC3N"},
    {0x00000100, "FLOAT16_2"}, {0x00000200, "FLOAT16_4"},
};

/* D3DPTFILTERCAPS_* */
constexpr BitName kFilterCapsNames[] = {
    {0x00000100, "MINFPOINT"},       {0x00000200, "MINFLINEAR"},        {0x00000400, "MINFANISOTROPIC"},
    {0x00000800, "MINFPYRAMIDALQUAD"}, {0x00001000, "MINFGAUSSIANQUAD"}, {0x00010000, "MIPFPOINT"},
    {0x00020000, "MIPFLINEAR"},      {0x00040000, "CONVOLUTIONMONO"},   {0x01000000, "MAGFPOINT"},
    {0x02000000, "MAGFLINEAR"},      {0x04000000, "MAGFANISOTROPIC"},   {0x08000000, "MAGFPYRAMIDALQUAD"},
    {0x10000000, "MAGFGAUSSIANQUAD"},
};

/* D3DPMISCCAPS_* (clarification 14) */
constexpr BitName kMiscCapsNames[] = {
    {0x00000002, "MASKZ"},
    {0x00000004, "LINEPATTERNREP"},
    {0x00000010, "CULLNONE"},
    {0x00000020, "CULLCW"},
    {0x00000040, "CULLCCW"},
    {0x00000080, "COLORWRITEENABLE"},
    {0x00000100, "CLIPPLANESCALEDPOINTS"},
    {0x00000200, "CLIPTLVERTS"},
    {0x00000400, "TSSARGTEMP"},
    {0x00000800, "BLENDOP"},
    {0x00001000, "NULLREFERENCE"},
    {0x00004000, "INDEPENDENTWRITEMASKS"},
    {0x00008000, "PERSTAGECONSTANT"},
    {0x00010000, "FOGANDSPECULARALPHA"},
    {0x00020000, "SEPARATEALPHABLEND"},
    {0x00040000, "MRTINDEPENDENTBITDEPTHS"},
    {0x00080000, "MRTPOSTPIXELSHADERBLENDING"},
    {0x00100000, "FOGVERTEXCLAMPED"},
    {0x00200000, "POSTBLENDSRGBCONVERT"},
};

/* D3DDEVCAPS2_* (clarification 14) */
constexpr BitName kDevCaps2Names[] = {
    {0x00000001, "STREAMOFFSET"},
    {0x00000002, "DMAPNPATCH"},
    {0x00000004, "ADAPTIVETESSRTPATCH"},
    {0x00000008, "ADAPTIVETESSNPATCH"},
    {0x00000010, "CAN_STRETCHRECT_FROM_TEXTURES"},
    {0x00000020, "PRESAMPLEDDMAPNPATCH"},
    {0x00000040, "VERTEXELEMENTSCANSHARESTREAMOFFSET"},
};

/* D3DVS20CAPS_*, D3DPS20CAPS_* */
constexpr BitName kVs20CapsNames[] = {{0x1, "PREDICATION"}};
constexpr BitName kPs20CapsNames[] = {
    {0x01, "ARBITRARYSWIZZLE"},     {0x02, "GRADIENTINSTRUCTIONS"},  {0x04, "PREDICATION"},
    {0x08, "NODEPENDENTREADLIMIT"}, {0x10, "NOTEXINSTRUCTIONLIMIT"},
};

/* The names of the bits set, joined with '|' in the table's order; bits the table doesn't name
   as one hex value at the end; "none" for 0. */
template <size_t N>
std::string
BitsText(uint32_t bits, const BitName (&names)[N]) {
  std::string s;
  uint32_t left = bits;
  for (const BitName &n : names) {
    if (!(bits & n.bit))
      continue;
    if (!s.empty())
      s += "|";
    s += n.name;
    left &= ~n.bit;
  }
  if (left) {
    if (!s.empty())
      s += "|";
    s += d9fail::Hex(left);
  }
  return s.empty() ? std::string("none") : s;
}

/* "0x00020001 (RENDERTARGET|QUERY_FILTER)" */
template <size_t N>
std::string
MaskText(uint32_t bits, const BitName (&names)[N]) {
  return d9fail::Hex(bits) + " (" + BitsText(bits, names) + ")";
}

/* D3DRESOURCETYPE */
inline std::string
ResourceTypeName(uint32_t type) {
  switch (type) {
  case 1: return "surface";
  case 2: return "volume";
  case 3: return "texture";
  case 4: return "volume texture";
  case 5: return "cube texture";
  case 6: return "vertex buffer";
  case 7: return "index buffer";
  default: return "resource type " + std::to_string(type);
  }
}

/* D3DDEVTYPE */
inline std::string
DeviceTypeName(uint32_t type) {
  switch (type) {
  case 1: return "HAL";
  case 2: return "REF";
  case 3: return "SW";
  case 4: return "NULLREF";
  default: return "device type " + std::to_string(type);
  }
}

/* D3DMULTISAMPLE_TYPE */
inline std::string
MultiSampleName(uint32_t type) {
  if (type == 0)
    return "no multisampling";
  if (type == 1)
    return "nonmaskable";
  return std::to_string(type) + " samples";
}

/* A success other than D3D_OK has a name too (and D3D_OK, clarification 14's OK lines). */
inline std::string
AnswerName(int32_t hr) {
  if (hr == 0)
    return "D3D_OK";
  if (uint32_t(hr) == kNoAutogen)
    return "D3DOK_NOAUTOGEN";
  if (hr == 1)
    return "S_FALSE";
  return d9fail::HResultName(hr);
}

/* ", adapter <n> <type>", left out for adapter 0 and HAL */
inline std::string
DeviceText(uint32_t adapter, uint32_t device_type) {
  if (adapter == 0 && device_type == 1)
    return std::string();
  return ", adapter " + std::to_string(adapter) + " " + DeviceTypeName(device_type);
}

inline std::string
FormatCheckArgs(uint32_t adapter, uint32_t device_type, uint32_t adapter_format, uint32_t usage, uint32_t rtype,
                uint32_t format) {
  return "usage " + MaskText(usage, kUsageNames) + ", " + ResourceTypeName(rtype) + ", format " +
         d9fail::FormatName(format) + ", adapter format " + d9fail::FormatName(adapter_format) +
         DeviceText(adapter, device_type);
}

inline std::string
MultiSampleArgs(uint32_t adapter, uint32_t device_type, uint32_t format, bool windowed, uint32_t type) {
  return "format " + d9fail::FormatName(format) + (windowed ? ", windowed, " : ", fullscreen, ") +
         MultiSampleName(type) + DeviceText(adapter, device_type);
}

inline std::string
DepthMatchArgs(uint32_t adapter, uint32_t device_type, uint32_t adapter_format, uint32_t target, uint32_t depth) {
  return "target " + d9fail::FormatName(target) + ", depth " + d9fail::FormatName(depth) + ", adapter format " +
         d9fail::FormatName(adapter_format) + DeviceText(adapter, device_type);
}

inline std::string
ConversionArgs(uint32_t adapter, uint32_t device_type, uint32_t source, uint32_t target) {
  return d9fail::FormatName(source) + " to " + d9fail::FormatName(target) + DeviceText(adapter, device_type);
}

/* "<Interface>::<Method> -> <answer>; <arguments>" */
inline std::string
AnswerText(const char *name, int32_t hr, const std::string &args) {
  return std::string(name) + " -> " + AnswerName(hr) + "; " + args;
}

class CheckLog {
public:
  /* An answer other than D3D_OK: the line to write now, or "" (seen before, or counted). `now_ns`
     is never 0. */
  std::string
  take(const char *name, int32_t hr, const std::string &args, uint64_t now_ns) {
    std::string text = AnswerText(name, hr, args);
    std::lock_guard<std::mutex> lock(mutex_);
    bool fresh = seen_.count(text) == 0;
    if (fresh && seen_.size() < kCheckKeys)
      seen_.insert(text);
    if (lines_ < kCheckLines) {
      if (!fresh)
        return std::string(); // once each
      lines_++;
      return "[d3d9] " + text;
    }
    more_++;
    if (fresh) {
      fresh_++;
      last_new_ = std::move(text);
    }
    if (due_ns_.load(std::memory_order_relaxed) == 0)
      due_ns_.store(now_ns + kPeriodNs, std::memory_order_relaxed);
    return std::string();
  }

  /* The time the count line is due, 0 when none waits: one relaxed load, for Present. */
  uint64_t
  dueNs() const {
    return due_ns_.load(std::memory_order_relaxed);
  }

  /* When due, the count line, and the counts start over; "" otherwise. */
  std::string
  countLine(uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t due = due_ns_.load(std::memory_order_relaxed);
    if (due == 0 || now_ns < due)
      return std::string();
    std::string line = "[d3d9] capability checks: " + std::to_string(more_) +
                       (more_ == 1 ? " more non-OK answer, " : " more non-OK answers, ") + std::to_string(fresh_) +
                       " not seen before";
    if (fresh_)
      line += " (last new: " + last_new_ + ")";
    more_ = 0;
    fresh_ = 0;
    last_new_.clear();
    due_ns_.store(0, std::memory_order_relaxed);
    return line;
  }

private:
  std::mutex mutex_;
  std::unordered_set<std::string> seen_;
  unsigned lines_ = 0;
  uint64_t more_ = 0;
  uint64_t fresh_ = 0;
  std::string last_new_;
  std::atomic<uint64_t> due_ns_{0};
};

/* D3DCAPS9's fields that decide a shader path, copied out by name. */
struct CapsView {
  uint32_t adapter = 0, device_type = 0;
  uint32_t vs_version = 0, ps_version = 0, max_vs_const = 0;
  uint32_t vs20_caps = 0;
  int32_t vs20_dynamic_flow = 0, vs20_temps = 0, vs20_static_flow = 0;
  uint32_t ps20_caps = 0;
  int32_t ps20_dynamic_flow = 0, ps20_temps = 0, ps20_static_flow = 0, ps20_slots = 0;
  uint32_t num_rts = 0, max_texture_width = 0, max_texture_height = 0;
  uint32_t texture_caps = 0, raster_caps = 0, decl_types = 0, stretch_rect_filter = 0;
  uint32_t max_vs30_slots = 0, max_ps30_slots = 0;
  /* clarification 14 */
  uint32_t primitive_misc = 0, dev_caps2 = 0, texture_filter = 0, vertex_texture_filter = 0;
};

template <typename Caps>
CapsView
CapsOf(const Caps &c) {
  CapsView v;
  v.adapter = uint32_t(c.AdapterOrdinal);
  v.device_type = uint32_t(c.DeviceType);
  v.vs_version = uint32_t(c.VertexShaderVersion);
  v.ps_version = uint32_t(c.PixelShaderVersion);
  v.max_vs_const = uint32_t(c.MaxVertexShaderConst);
  v.vs20_caps = uint32_t(c.VS20Caps.Caps);
  v.vs20_dynamic_flow = int32_t(c.VS20Caps.DynamicFlowControlDepth);
  v.vs20_temps = int32_t(c.VS20Caps.NumTemps);
  v.vs20_static_flow = int32_t(c.VS20Caps.StaticFlowControlDepth);
  v.ps20_caps = uint32_t(c.PS20Caps.Caps);
  v.ps20_dynamic_flow = int32_t(c.PS20Caps.DynamicFlowControlDepth);
  v.ps20_temps = int32_t(c.PS20Caps.NumTemps);
  v.ps20_static_flow = int32_t(c.PS20Caps.StaticFlowControlDepth);
  v.ps20_slots = int32_t(c.PS20Caps.NumInstructionSlots);
  v.num_rts = uint32_t(c.NumSimultaneousRTs);
  v.max_texture_width = uint32_t(c.MaxTextureWidth);
  v.max_texture_height = uint32_t(c.MaxTextureHeight);
  v.texture_caps = uint32_t(c.TextureCaps);
  v.raster_caps = uint32_t(c.RasterCaps);
  v.decl_types = uint32_t(c.DeclTypes);
  v.stretch_rect_filter = uint32_t(c.StretchRectFilterCaps);
  v.max_vs30_slots = uint32_t(c.MaxVertexShader30InstructionSlots);
  v.max_ps30_slots = uint32_t(c.MaxPixelShader30InstructionSlots);
  v.primitive_misc = uint32_t(c.PrimitiveMiscCaps);
  v.dev_caps2 = uint32_t(c.DevCaps2);
  v.texture_filter = uint32_t(c.TextureFilterCaps);
  v.vertex_texture_filter = uint32_t(c.VertexTextureFilterCaps);
  return v;
}

/* The lines written once, at the first GetDeviceCaps. */
inline std::vector<std::string>
CapsLines(const CapsView &c) {
  std::vector<std::string> lines;
  lines.push_back(
      "[d3d9] caps at the first GetDeviceCaps (adapter " + std::to_string(c.adapter) + ", " +
      DeviceTypeName(c.device_type) + "): " + d9fail::ShaderVersionToken(true, c.vs_version) + ", " +
      d9fail::ShaderVersionToken(true, c.ps_version) + ", MaxVertexShaderConst " + std::to_string(c.max_vs_const) +
      ", NumSimultaneousRTs " + std::to_string(c.num_rts) + ", MaxTexture " + std::to_string(c.max_texture_width) +
      "x" + std::to_string(c.max_texture_height) + ", MaxVertexShader30InstructionSlots " +
      std::to_string(c.max_vs30_slots) + ", MaxPixelShader30InstructionSlots " + std::to_string(c.max_ps30_slots)
  );
  lines.push_back(
      "[d3d9] caps: VS20Caps " + BitsText(c.vs20_caps, kVs20CapsNames) + ", dynamic flow " +
      std::to_string(c.vs20_dynamic_flow) + ", temps " + std::to_string(c.vs20_temps) + ", static flow " +
      std::to_string(c.vs20_static_flow) + "; PS20Caps " + BitsText(c.ps20_caps, kPs20CapsNames) +
      ", dynamic flow " + std::to_string(c.ps20_dynamic_flow) + ", temps " + std::to_string(c.ps20_temps) +
      ", static flow " + std::to_string(c.ps20_static_flow) + ", instruction slots " + std::to_string(c.ps20_slots)
  );
  lines.push_back("[d3d9] caps: TextureCaps " + MaskText(c.texture_caps, kTextureCapsNames));
  lines.push_back("[d3d9] caps: RasterCaps " + MaskText(c.raster_caps, kRasterCapsNames));
  lines.push_back(
      "[d3d9] caps: DeclTypes " + MaskText(c.decl_types, kDeclTypeNames) + "; StretchRectFilterCaps " +
      MaskText(c.stretch_rect_filter, kFilterCapsNames)
  );
  /* clarification 14 */
  lines.push_back(
      "[d3d9] caps: PrimitiveMiscCaps " + MaskText(c.primitive_misc, kMiscCapsNames) + "; DevCaps2 " +
      MaskText(c.dev_caps2, kDevCaps2Names)
  );
  lines.push_back(
      "[d3d9] caps: TextureFilterCaps " + MaskText(c.texture_filter, kFilterCapsNames) + "; VertexTextureFilterCaps " +
      MaskText(c.vertex_texture_filter, kFilterCapsNames)
  );
  return lines;
}

/* Clarification 14: the device's first GetAvailableTextureMem answer, with the caps:
   "[d3d9] caps: GetAvailableTextureMem 1024 MB (1073741824 bytes), the first answer" */
inline std::string
TextureMemLine(uint64_t bytes) {
  return "[d3d9] caps: GetAvailableTextureMem " + std::to_string(bytes >> 20) + " MB (" + std::to_string(bytes) +
         " bytes), the first answer";
}

/* ---- Clarification 14: CheckDeviceMultiSampleType, one line per format ---- */

constexpr unsigned kMultiSampleFormats = 64;
constexpr uint64_t kSettleNs = 1'000'000'000ull; // a format's line after 1 s without a new answer

/* The sample types in a mask of bits 0-16: "none, nonmaskable, 2, 4, 8 samples", runs as "9-16" */
inline std::string
SampleSetText(uint32_t mask) {
  std::string s;
  auto add = [&s](const std::string &part) {
    if (!s.empty())
      s += ", ";
    s += part;
  };
  if (mask & 1u)
    add("none");
  if (mask & 2u)
    add("nonmaskable");
  for (unsigned n = 2; n <= 16; n++) {
    if (!(mask & (1u << n)))
      continue;
    unsigned last = n;
    while (last + 1 <= 16 && (mask & (1u << (last + 1))))
      last++;
    add(last - n >= 2 ? std::to_string(n) + "-" + std::to_string(last)
                      : std::to_string(n) + (last > n ? ", " + std::to_string(last) : std::string()));
    n = last;
  }
  return s.empty() ? s : s + ((mask & ~3u) ? " samples" : "");
}

/* "[d3d9] IDirect3D9::CheckDeviceMultiSampleType format X8R8G8B8: D3D_OK for none, nonmaskable, 2,
   4, 8 samples; D3DERR_NOTAVAILABLE for 3, 5-7, 9-16 samples; D3DERR_INVALIDCALL for some" */
inline std::string
MultiSampleLine(uint32_t format, uint32_t ok, uint32_t refused, bool invalid) {
  std::string line = "[d3d9] IDirect3D9::CheckDeviceMultiSampleType format " + d9fail::FormatName(format) + ":";
  const char *separator = " ";
  if (ok) {
    line += separator + std::string("D3D_OK for ") + SampleSetText(ok);
    separator = "; ";
  }
  if (refused) {
    line += separator + std::string("D3DERR_NOTAVAILABLE for ") + SampleSetText(refused);
    separator = "; ";
  }
  if (invalid)
    line += separator + std::string("D3DERR_INVALIDCALL for some (a type past 16 or a bad format)");
  return line;
}

class MultiSampleLog {
public:
  /* An answer of CheckDeviceMultiSampleType(format, type); `now_ns` never 0. */
  void
  take(uint32_t format, uint32_t type, int32_t hr, uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    Entry *e = find(format);
    if (!e) {
      if (entries_.size() >= kMultiSampleFormats)
        return;
      entries_.push_back(Entry{format});
      e = &entries_.back();
    }
    const bool in_mask = type <= 16;
    bool changed = false;
    if (uint32_t(hr) == 0x8876086Cu || !in_mask) { // D3DERR_INVALIDCALL, or a type past the mask
      changed = !e->invalid;
      e->invalid = true;
    } else if (hr < 0) {
      changed = !(e->refused & (1u << type));
      e->refused |= 1u << type;
    } else {
      changed = !(e->ok & (1u << type));
      e->ok |= 1u << type;
    }
    if (changed) {
      e->changed_ns = now_ns;
      const uint64_t due = now_ns + kSettleNs, current = due_ns_.load(std::memory_order_relaxed);
      if (current == 0 || due < current)
        due_ns_.store(due, std::memory_order_relaxed);
    }
  }

  /* The earliest time a line is due, 0 when none waits (one relaxed load, for Present). */
  uint64_t
  dueNs() const {
    return due_ns_.load(std::memory_order_relaxed);
  }

  /* The lines of the formats whose answers grew and then settled for 1 s (the whole set each
     time); the next due time after them. */
  std::vector<std::string>
  lines(uint64_t now_ns) {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t next = 0;
    for (Entry &e : entries_) {
      const bool pending = e.ok != e.written_ok || e.refused != e.written_refused || e.invalid != e.written_invalid;
      if (!pending)
        continue;
      if (now_ns >= e.changed_ns + kSettleNs) {
        out.push_back(MultiSampleLine(e.format, e.ok, e.refused, e.invalid));
        e.written_ok = e.ok;
        e.written_refused = e.refused;
        e.written_invalid = e.invalid;
      } else if (next == 0 || e.changed_ns + kSettleNs < next) {
        next = e.changed_ns + kSettleNs;
      }
    }
    due_ns_.store(next, std::memory_order_relaxed);
    return out;
  }

private:
  struct Entry {
    uint32_t format = 0;
    uint32_t ok = 0, refused = 0;
    bool invalid = false;
    uint32_t written_ok = 0, written_refused = 0;
    bool written_invalid = false;
    uint64_t changed_ns = 0;
  };

  Entry *
  find(uint32_t format) {
    for (Entry &e : entries_)
      if (e.format == format)
        return &e;
    return nullptr;
  }

  std::mutex mutex_;
  std::vector<Entry> entries_;
  std::atomic<uint64_t> due_ns_{0};
};

/* ---- Clarification 14: every distinct CheckDeviceFormat answer, OK too, once ---- */

constexpr unsigned kFormatLines = 512;

struct FormatKey {
  uint32_t adapter = 0, device_type = 0, adapter_format = 0, usage = 0, rtype = 0, format = 0;
  int32_t hr = 0;

  bool
  operator==(const FormatKey &o) const {
    return adapter == o.adapter && device_type == o.device_type && adapter_format == o.adapter_format &&
           usage == o.usage && rtype == o.rtype && format == o.format && hr == o.hr;
  }
};

struct FormatKeyHash {
  size_t
  operator()(const FormatKey &k) const {
    uint64_t h = 1469598103934665603ull; // FNV-1a over the fields
    for (uint32_t v : {k.adapter, k.device_type, k.adapter_format, k.usage, k.rtype, k.format, uint32_t(k.hr)}) {
      h ^= v;
      h *= 1099511628211ull;
    }
    return size_t(h);
  }
};

/* The line of one answer: "[d3d9] IDirect3D9::CheckDeviceFormat -> D3D_OK; usage ..., texture, ..." */
inline std::string
FormatAnswerLine(const FormatKey &k) {
  return "[d3d9] " +
         AnswerText(
             "IDirect3D9::CheckDeviceFormat", k.hr,
             FormatCheckArgs(k.adapter, k.device_type, k.adapter_format, k.usage, k.rtype, k.format)
         );
}

class FormatAnswerLog {
public:
  /* true: the answer's first time and room left, write its line; false: seen before, or (past
     kFormatLines) counted, with the count line every 10 s while new ones come */
  bool
  take(const FormatKey &k, uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (seen_.count(k))
      return false;
    if (seen_.size() < kFormatLines) {
      seen_.insert(k);
      return true;
    }
    if (unlogged_.size() < kCheckKeys && unlogged_.insert(k).second) {
      more_++;
      if (due_ns_.load(std::memory_order_relaxed) == 0)
        due_ns_.store(now_ns + kPeriodNs, std::memory_order_relaxed);
    }
    return false;
  }

  uint64_t
  dueNs() const {
    return due_ns_.load(std::memory_order_relaxed);
  }

  /* "[d3d9] IDirect3D9::CheckDeviceFormat: <n> more distinct answers past the 512 logged" */
  std::string
  countLine(uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t due = due_ns_.load(std::memory_order_relaxed);
    if (due == 0 || now_ns < due)
      return std::string();
    std::string line = "[d3d9] IDirect3D9::CheckDeviceFormat: " + std::to_string(more_) +
                       (more_ == 1 ? " more distinct answer" : " more distinct answers") + " past the " +
                       std::to_string(kFormatLines) + " logged";
    more_ = 0;
    due_ns_.store(0, std::memory_order_relaxed);
    return line;
  }

private:
  std::mutex mutex_;
  std::unordered_set<FormatKey, FormatKeyHash> seen_, unlogged_;
  uint64_t more_ = 0;
  std::atomic<uint64_t> due_ns_{0};
};

/* The order of the summary: shader versions from the highest down, a vertex shader before the
   pixel shader of the same version; words that aren't a version after them, then "other". */
inline bool
TokenBefore(uint32_t a, uint32_t b) {
  auto rank = [](uint32_t t) -> uint64_t {
    const uint32_t kind = t >> 16;
    if (kind != 0xFFFEu && kind != 0xFFFFu)
      return (uint64_t(1) << 40) | t; // not a version: after them, by value
    const uint32_t version = t & 0xFFFFu;
    return (uint64_t(0xFFFFu - version) << 1) | (kind == 0xFFFFu ? 1u : 0u);
  };
  return rank(a) < rank(b);
}

inline std::string
ShaderCountsLine(std::vector<std::pair<uint32_t, uint64_t>> counts, uint64_t other) {
  std::sort(counts.begin(), counts.end(), [](const auto &a, const auto &b) { return TokenBefore(a.first, b.first); });
  std::string line = "[d3d9] shaders created:";
  const char *separator = " ";
  for (const auto &entry : counts) {
    line += separator + d9fail::ShaderVersionToken(true, entry.first) + " " + std::to_string(entry.second);
    separator = ", ";
  }
  if (other)
    line += separator + std::string("other ") + std::to_string(other);
  return line;
}

class ShaderCounts {
public:
  /* A shader was created with version token `token` at `now_ns` (never 0). */
  void
  add(uint32_t token, uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(counts_.begin(), counts_.end(), [token](const auto &e) { return e.first == token; });
    if (it != counts_.end())
      it->second++;
    else if (counts_.size() < kShaderTokens)
      counts_.emplace_back(token, 1);
    else
      other_++;
    changed_ = true;
    if (next_ns_ == 0)
      next_ns_ = now_ns + kPeriodNs; // the first line 10 s after the first shader
    due_ns_.store(next_ns_, std::memory_order_relaxed);
  }

  /* When a line waits, the time it is due; 0 otherwise. One relaxed load, for Present. */
  uint64_t
  dueNs() const {
    return due_ns_.load(std::memory_order_relaxed);
  }

  /* When due, the summary (all shaders since the start), and the next one 10 s later at the
     earliest, if the counts change; "" otherwise. */
  std::string
  line(uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!changed_ || now_ns < next_ns_)
      return std::string();
    changed_ = false;
    next_ns_ = now_ns + kPeriodNs;
    due_ns_.store(0, std::memory_order_relaxed);
    return ShaderCountsLine(counts_, other_);
  }

private:
  std::mutex mutex_;
  std::vector<std::pair<uint32_t, uint64_t>> counts_;
  uint64_t other_ = 0;
  bool changed_ = false;
  uint64_t next_ns_ = 0;
  std::atomic<uint64_t> due_ns_{0};
};

} // namespace dxmt::d9caps
