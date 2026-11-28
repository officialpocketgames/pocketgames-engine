// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 11 (d3d9/d3d9_caps_log.hpp): the capability answers that may decide a
// game's shader path.
// - The bit tables and numbers against the MinGW-w64 d3d9.h / d3d9types.h / d3d9caps.h.
// - The check lines for the four Check* calls, the once-each rule, the first 20 in full, then the
//   counts every 10 s.
// - The caps lines from a D3DCAPS9 filled as the frontend fills it (CapsOf by field name).
// - The shaders-created summary: its order, the first line 10 s after the first shader, then at
//   most every 10 s and only when the counts changed.

#include "test_common.hpp"

#include "d3d9_caps_log.hpp"

#include <d3d9.h>

#include <cstring>
#include <string>
#include <vector>

using namespace dxmt::d9caps;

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

constexpr uint64_t kSecond = 1'000'000'000ull;

struct Expect {
  uint32_t value;
  const char *name;
};

/* every entry of a table, in order, against the header's macro of the same name */
template <size_t N, size_t M>
void
CheckTable(const BitName (&table)[N], const Expect (&expect)[M]) {
  CHECK_EQ(N, M);
  for (size_t i = 0; i < N && i < M; i++) {
    CHECK_EQ(table[i].bit, expect[i].value);
    CHECK_STR(table[i].name, expect[i].name);
  }
}

void
TestTables() {
  const Expect usage[] = {
      {D3DUSAGE_RENDERTARGET, "RENDERTARGET"},
      {D3DUSAGE_DEPTHSTENCIL, "DEPTHSTENCIL"},
      {D3DUSAGE_WRITEONLY, "WRITEONLY"},
      {D3DUSAGE_SOFTWAREPROCESSING, "SOFTWAREPROCESSING"},
      {D3DUSAGE_DONOTCLIP, "DONOTCLIP"},
      {D3DUSAGE_POINTS, "POINTS"},
      {D3DUSAGE_RTPATCHES, "RTPATCHES"},
      {D3DUSAGE_NPATCHES, "NPATCHES"},
      {D3DUSAGE_DYNAMIC, "DYNAMIC"},
      {D3DUSAGE_AUTOGENMIPMAP, "AUTOGENMIPMAP"},
      {D3DUSAGE_RESTRICTED_CONTENT, "RESTRICTED_CONTENT"},
      {D3DUSAGE_RESTRICT_SHARED_RESOURCE_DRIVER, "RESTRICT_SHARED_RESOURCE_DRIVER"},
      {D3DUSAGE_RESTRICT_SHARED_RESOURCE, "RESTRICT_SHARED_RESOURCE"},
      {D3DUSAGE_DMAP, "DMAP"},
      {D3DUSAGE_QUERY_LEGACYBUMPMAP, "QUERY_LEGACYBUMPMAP"},
      {D3DUSAGE_QUERY_SRGBREAD, "QUERY_SRGBREAD"},
      {D3DUSAGE_QUERY_FILTER, "QUERY_FILTER"},
      {D3DUSAGE_QUERY_SRGBWRITE, "QUERY_SRGBWRITE"},
      {D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING, "QUERY_POSTPIXELSHADER_BLENDING"},
      {D3DUSAGE_QUERY_VERTEXTEXTURE, "QUERY_VERTEXTEXTURE"},
      {D3DUSAGE_QUERY_WRAPANDMIP, "QUERY_WRAPANDMIP"},
      {D3DUSAGE_NONSECURE, "NONSECURE"},
      {D3DUSAGE_TEXTAPI, "TEXTAPI"},
  };
  CheckTable(kUsageNames, usage);
  const Expect texture[] = {
      {D3DPTEXTURECAPS_PERSPECTIVE, "PERSPECTIVE"},
      {D3DPTEXTURECAPS_POW2, "POW2"},
      {D3DPTEXTURECAPS_ALPHA, "ALPHA"},
      {D3DPTEXTURECAPS_SQUAREONLY, "SQUAREONLY"},
      {D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE, "TEXREPEATNOTSCALEDBYSIZE"},
      {D3DPTEXTURECAPS_ALPHAPALETTE, "ALPHAPALETTE"},
      {D3DPTEXTURECAPS_NONPOW2CONDITIONAL, "NONPOW2CONDITIONAL"},
      {D3DPTEXTURECAPS_PROJECTED, "PROJECTED"},
      {D3DPTEXTURECAPS_CUBEMAP, "CUBEMAP"},
      {D3DPTEXTURECAPS_VOLUMEMAP, "VOLUMEMAP"},
      {D3DPTEXTURECAPS_MIPMAP, "MIPMAP"},
      {D3DPTEXTURECAPS_MIPVOLUMEMAP, "MIPVOLUMEMAP"},
      {D3DPTEXTURECAPS_MIPCUBEMAP, "MIPCUBEMAP"},
      {D3DPTEXTURECAPS_CUBEMAP_POW2, "CUBEMAP_POW2"},
      {D3DPTEXTURECAPS_VOLUMEMAP_POW2, "VOLUMEMAP_POW2"},
      {D3DPTEXTURECAPS_NOPROJECTEDBUMPENV, "NOPROJECTEDBUMPENV"},
  };
  CheckTable(kTextureCapsNames, texture);
  const Expect raster[] = {
      {D3DPRASTERCAPS_DITHER, "DITHER"},
      {D3DPRASTERCAPS_ZTEST, "ZTEST"},
      {D3DPRASTERCAPS_FOGVERTEX, "FOGVERTEX"},
      {D3DPRASTERCAPS_FOGTABLE, "FOGTABLE"},
      {D3DPRASTERCAPS_MIPMAPLODBIAS, "MIPMAPLODBIAS"},
      {D3DPRASTERCAPS_ZBUFFERLESSHSR, "ZBUFFERLESSHSR"},
      {D3DPRASTERCAPS_FOGRANGE, "FOGRANGE"},
      {D3DPRASTERCAPS_ANISOTROPY, "ANISOTROPY"},
      {D3DPRASTERCAPS_WBUFFER, "WBUFFER"},
      {D3DPRASTERCAPS_WFOG, "WFOG"},
      {D3DPRASTERCAPS_ZFOG, "ZFOG"},
      {D3DPRASTERCAPS_COLORPERSPECTIVE, "COLORPERSPECTIVE"},
      {D3DPRASTERCAPS_SCISSORTEST, "SCISSORTEST"},
      {D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS, "SLOPESCALEDEPTHBIAS"},
      {D3DPRASTERCAPS_DEPTHBIAS, "DEPTHBIAS"},
      {D3DPRASTERCAPS_MULTISAMPLE_TOGGLE, "MULTISAMPLE_TOGGLE"},
  };
  CheckTable(kRasterCapsNames, raster);
  const Expect decl[] = {
      {D3DDTCAPS_UBYTE4, "UBYTE4"},     {D3DDTCAPS_UBYTE4N, "UBYTE4N"},     {D3DDTCAPS_SHORT2N, "SHORT2N"},
      {D3DDTCAPS_SHORT4N, "SHORT4N"},   {D3DDTCAPS_USHORT2N, "USHORT2N"},   {D3DDTCAPS_USHORT4N, "USHORT4N"},
      {D3DDTCAPS_UDEC3, "UDEC3"},       {D3DDTCAPS_DEC3N, "DEC3N"},         {D3DDTCAPS_FLOAT16_2, "FLOAT16_2"},
      {D3DDTCAPS_FLOAT16_4, "FLOAT16_4"},
  };
  CheckTable(kDeclTypeNames, decl);
  const Expect filter[] = {
      {D3DPTFILTERCAPS_MINFPOINT, "MINFPOINT"},
      {D3DPTFILTERCAPS_MINFLINEAR, "MINFLINEAR"},
      {D3DPTFILTERCAPS_MINFANISOTROPIC, "MINFANISOTROPIC"},
      {D3DPTFILTERCAPS_MINFPYRAMIDALQUAD, "MINFPYRAMIDALQUAD"},
      {D3DPTFILTERCAPS_MINFGAUSSIANQUAD, "MINFGAUSSIANQUAD"},
      {D3DPTFILTERCAPS_MIPFPOINT, "MIPFPOINT"},
      {D3DPTFILTERCAPS_MIPFLINEAR, "MIPFLINEAR"},
      {D3DPTFILTERCAPS_CONVOLUTIONMONO, "CONVOLUTIONMONO"},
      {D3DPTFILTERCAPS_MAGFPOINT, "MAGFPOINT"},
      {D3DPTFILTERCAPS_MAGFLINEAR, "MAGFLINEAR"},
      {D3DPTFILTERCAPS_MAGFANISOTROPIC, "MAGFANISOTROPIC"},
      {D3DPTFILTERCAPS_MAGFPYRAMIDALQUAD, "MAGFPYRAMIDALQUAD"},
      {D3DPTFILTERCAPS_MAGFGAUSSIANQUAD, "MAGFGAUSSIANQUAD"},
  };
  CheckTable(kFilterCapsNames, filter);
  const Expect vs20[] = {{D3DVS20CAPS_PREDICATION, "PREDICATION"}};
  CheckTable(kVs20CapsNames, vs20);
  const Expect ps20[] = {
      {D3DPS20CAPS_ARBITRARYSWIZZLE, "ARBITRARYSWIZZLE"},
      {D3DPS20CAPS_GRADIENTINSTRUCTIONS, "GRADIENTINSTRUCTIONS"},
      {D3DPS20CAPS_PREDICATION, "PREDICATION"},
      {D3DPS20CAPS_NODEPENDENTREADLIMIT, "NODEPENDENTREADLIMIT"},
      {D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT, "NOTEXINSTRUCTIONLIMIT"},
  };
  CheckTable(kPs20CapsNames, ps20);

  CHECK_EQ(kNoAutogen, uint32_t(D3DOK_NOAUTOGEN));
  CHECK_STR(AnswerName(D3DOK_NOAUTOGEN), "D3DOK_NOAUTOGEN");
  CHECK_STR(AnswerName(D3DERR_NOTAVAILABLE), "D3DERR_NOTAVAILABLE");
  CHECK_STR(AnswerName(D3DERR_INVALIDCALL), "D3DERR_INVALIDCALL");
  CHECK_STR(AnswerName(1), "S_FALSE");
  CHECK_STR(ResourceTypeName(D3DRTYPE_SURFACE), "surface");
  CHECK_STR(ResourceTypeName(D3DRTYPE_VOLUME), "volume");
  CHECK_STR(ResourceTypeName(D3DRTYPE_TEXTURE), "texture");
  CHECK_STR(ResourceTypeName(D3DRTYPE_VOLUMETEXTURE), "volume texture");
  CHECK_STR(ResourceTypeName(D3DRTYPE_CUBETEXTURE), "cube texture");
  CHECK_STR(ResourceTypeName(D3DRTYPE_VERTEXBUFFER), "vertex buffer");
  CHECK_STR(ResourceTypeName(D3DRTYPE_INDEXBUFFER), "index buffer");
  CHECK_STR(ResourceTypeName(9), "resource type 9");
  CHECK_STR(DeviceTypeName(D3DDEVTYPE_HAL), "HAL");
  CHECK_STR(DeviceTypeName(D3DDEVTYPE_REF), "REF");
  CHECK_STR(DeviceTypeName(D3DDEVTYPE_SW), "SW");
  CHECK_STR(DeviceTypeName(D3DDEVTYPE_NULLREF), "NULLREF");
  CHECK_STR(MultiSampleName(D3DMULTISAMPLE_NONE), "no multisampling");
  CHECK_STR(MultiSampleName(D3DMULTISAMPLE_NONMASKABLE), "nonmaskable");
  CHECK_STR(MultiSampleName(D3DMULTISAMPLE_4_SAMPLES), "4 samples");

  CHECK_STR(BitsText(0, kUsageNames), "none");
  CHECK_STR(MaskText(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_FILTER, kUsageNames),
            "0x00020001 (RENDERTARGET|QUERY_FILTER)");
  CHECK_STR(MaskText(0x40000004u, kUsageNames), "0x40000004 (0x40000004)"); // bits without a name
  CHECK_STR(MaskText(D3DUSAGE_DYNAMIC | 0x80000000u, kUsageNames), "0x80000200 (DYNAMIC|0x80000000)");
}

void
TestCheckArgs() {
  CHECK_STR(FormatCheckArgs(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_R32F),
            "usage 0x00000001 (RENDERTARGET), texture, format R32F, adapter format X8R8G8B8");
  CHECK_STR(FormatCheckArgs(1, D3DDEVTYPE_REF, D3DFMT_X8R8G8B8, 0, D3DRTYPE_SURFACE, MAKEFOURCC('I', 'N', 'T', 'Z')),
            "usage 0x00000000 (none), surface, format INTZ, adapter format X8R8G8B8, adapter 1 REF");
  CHECK_STR(MultiSampleArgs(0, D3DDEVTYPE_HAL, D3DFMT_A8R8G8B8, true, D3DMULTISAMPLE_8_SAMPLES),
            "format A8R8G8B8, windowed, 8 samples");
  CHECK_STR(MultiSampleArgs(0, D3DDEVTYPE_HAL, D3DFMT_D24S8, false, D3DMULTISAMPLE_NONMASKABLE),
            "format D24S8, fullscreen, nonmaskable");
  CHECK_STR(DepthMatchArgs(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A16B16G16R16F, D3DFMT_D24S8),
            "target A16B16G16R16F, depth D24S8, adapter format X8R8G8B8");
  CHECK_STR(ConversionArgs(0, D3DDEVTYPE_HAL, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5), "A8R8G8B8 to R5G6B5");
  CHECK_STR(AnswerText("IDirect3D9::CheckDeviceFormat", D3DOK_NOAUTOGEN, "x"),
            "IDirect3D9::CheckDeviceFormat -> D3DOK_NOAUTOGEN; x");
}

void
TestCheckLog() {
  CheckLog log;
  const char *name = "IDirect3D9::CheckDeviceFormat";
  uint64_t now = kSecond;
  const std::string a = FormatCheckArgs(0, 1, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_R32F);
  CHECK_STR(log.take(name, D3DERR_NOTAVAILABLE, a, now),
            "[d3d9] IDirect3D9::CheckDeviceFormat -> D3DERR_NOTAVAILABLE; usage 0x00000001 (RENDERTARGET), texture, "
            "format R32F, adapter format X8R8G8B8");
  CHECK_STR(log.take(name, D3DERR_NOTAVAILABLE, a, now), ""); // once each
  CHECK(!log.take(name, D3DERR_INVALIDCALL, a, now).empty()); // another result: another answer
  CHECK(!log.take("IDirect3D9::CheckDepthStencilMatch", D3DERR_NOTAVAILABLE, a, now).empty()); // another call
  CHECK_EQ(log.dueNs(), 0); // repeats before the first 20 are not counted
  for (unsigned i = 3; i < kCheckLines; i++)
    CHECK(!log.take(name, D3DERR_NOTAVAILABLE, "format " + std::to_string(i), now).empty());
  /* past the first 20: counted, not written */
  CHECK_STR(log.take(name, D3DERR_NOTAVAILABLE, "format 100", now), "");
  CHECK_EQ(log.dueNs(), now + kPeriodNs);
  CHECK_STR(log.take(name, D3DERR_NOTAVAILABLE, a, now + kSecond), "");            // a repeat
  CHECK_STR(log.take(name, D3DERR_NOTAVAILABLE, "format 101", now + 2 * kSecond), ""); // new
  CHECK_STR(log.countLine(now + 9 * kSecond), ""); // not yet
  CHECK_STR(log.countLine(now + kPeriodNs),
            "[d3d9] capability checks: 3 more non-OK answers, 2 not seen before (last new: "
            "IDirect3D9::CheckDeviceFormat -> D3DERR_NOTAVAILABLE; format 101)");
  CHECK_EQ(log.dueNs(), 0);
  CHECK_STR(log.countLine(now + 30 * kSecond), ""); // nothing since
  CHECK_STR(log.take(name, D3DERR_NOTAVAILABLE, a, now + 40 * kSecond), "");
  CHECK_EQ(log.dueNs(), now + 50 * kSecond);
  CHECK_STR(log.countLine(now + 50 * kSecond), "[d3d9] capability checks: 1 more non-OK answer, 0 not seen before");
}

void
TestCapsLines() {
  D3DCAPS9 caps;
  std::memset(&caps, 0, sizeof(caps));
  caps.AdapterOrdinal = 0;
  caps.DeviceType = D3DDEVTYPE_HAL;
  caps.VertexShaderVersion = D3DVS_VERSION(3, 0);
  caps.PixelShaderVersion = D3DPS_VERSION(3, 0);
  caps.MaxVertexShaderConst = 256;
  caps.VS20Caps.Caps = D3DVS20CAPS_PREDICATION;
  caps.VS20Caps.DynamicFlowControlDepth = 24;
  caps.VS20Caps.NumTemps = 32;
  caps.VS20Caps.StaticFlowControlDepth = 4;
  caps.PS20Caps.Caps = D3DPS20CAPS_ARBITRARYSWIZZLE | D3DPS20CAPS_GRADIENTINSTRUCTIONS | D3DPS20CAPS_PREDICATION |
                       D3DPS20CAPS_NODEPENDENTREADLIMIT | D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT;
  caps.PS20Caps.DynamicFlowControlDepth = 24;
  caps.PS20Caps.NumTemps = 32;
  caps.PS20Caps.StaticFlowControlDepth = 4;
  caps.PS20Caps.NumInstructionSlots = 512;
  caps.NumSimultaneousRTs = 4;
  caps.MaxTextureWidth = 8192;
  caps.MaxTextureHeight = 4096;
  caps.TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_MIPMAP |
                     D3DPTEXTURECAPS_CUBEMAP;
  caps.RasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SCISSORTEST | 0x00000002u;
  caps.DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_FLOAT16_4;
  caps.StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
  caps.MaxVertexShader30InstructionSlots = 32768;
  caps.MaxPixelShader30InstructionSlots = 32768;

  const std::vector<std::string> lines = CapsLines(CapsOf(caps));
  CHECK_EQ(lines.size(), 5);
  if (lines.size() != 5)
    return;
  CHECK_STR(lines[0], "[d3d9] caps at the first GetDeviceCaps (adapter 0, HAL): vs_3_0, ps_3_0, MaxVertexShaderConst "
                      "256, NumSimultaneousRTs 4, MaxTexture 8192x4096, MaxVertexShader30InstructionSlots 32768, "
                      "MaxPixelShader30InstructionSlots 32768");
  CHECK_STR(lines[1], "[d3d9] caps: VS20Caps PREDICATION, dynamic flow 24, temps 32, static flow 4; PS20Caps "
                      "ARBITRARYSWIZZLE|GRADIENTINSTRUCTIONS|PREDICATION|NODEPENDENTREADLIMIT|NOTEXINSTRUCTIONLIMIT, "
                      "dynamic flow 24, temps 32, static flow 4, instruction slots 512");
  CHECK_STR(lines[2], "[d3d9] caps: TextureCaps 0x00004805 (PERSPECTIVE|ALPHA|CUBEMAP|MIPMAP)");
  CHECK_STR(lines[3], "[d3d9] caps: RasterCaps 0x01000012 (ZTEST|SCISSORTEST|0x00000002)");
  CHECK_STR(lines[4], "[d3d9] caps: DeclTypes 0x00000203 (UBYTE4|UBYTE4N|FLOAT16_4); StretchRectFilterCaps "
                      "0x02000100 (MINFPOINT|MAGFLINEAR)");

  /* a ps_2_0 part with no 2.0 extras */
  caps.PixelShaderVersion = D3DPS_VERSION(2, 0);
  caps.VertexShaderVersion = D3DVS_VERSION(2, 0);
  caps.PS20Caps.Caps = 0;
  caps.VS20Caps.Caps = 0;
  caps.AdapterOrdinal = 1;
  caps.DeviceType = D3DDEVTYPE_REF;
  const std::vector<std::string> lines2 = CapsLines(CapsOf(caps));
  CHECK(lines2.size() == 5 && lines2[0].find("(adapter 1, REF): vs_2_0, ps_2_0,") != std::string::npos);
  CHECK(lines2.size() == 5 && lines2[1].find("VS20Caps none,") != std::string::npos &&
        lines2[1].find("PS20Caps none,") != std::string::npos);
}

void
TestShaderCounts() {
  CHECK(TokenBefore(D3DVS_VERSION(3, 0), D3DPS_VERSION(3, 0)));
  CHECK(TokenBefore(D3DPS_VERSION(3, 0), D3DVS_VERSION(2, 0)));
  CHECK(TokenBefore(D3DPS_VERSION(1, 4), D3DPS_VERSION(1, 1)));
  CHECK(TokenBefore(D3DPS_VERSION(1, 1), 0x12345678u)); // not a version: last
  CHECK(!TokenBefore(D3DPS_VERSION(3, 0), D3DVS_VERSION(3, 0)));

  ShaderCounts counts;
  const uint64_t t0 = 5 * kSecond;
  CHECK_EQ(counts.dueNs(), 0);
  CHECK_STR(counts.line(t0), ""); // nothing created
  counts.add(D3DPS_VERSION(3, 0), t0);
  counts.add(D3DVS_VERSION(2, 0), t0);
  counts.add(D3DVS_VERSION(3, 0), t0 + kSecond);
  counts.add(D3DPS_VERSION(3, 0), t0 + kSecond);
  counts.add(D3DPS_VERSION(1, 4), t0 + kSecond);
  counts.add(D3DVS_VERSION(3, 0), t0 + 2 * kSecond);
  counts.add(D3DPS_VERSION(3, 0), t0 + 2 * kSecond);
  CHECK_EQ(counts.dueNs(), t0 + kPeriodNs); // 10 s after the first shader
  CHECK_STR(counts.line(t0 + 9 * kSecond), "");
  CHECK_STR(counts.line(t0 + kPeriodNs), "[d3d9] shaders created: vs_3_0 2, ps_3_0 3, vs_2_0 1, ps_1_4 1");
  CHECK_EQ(counts.dueNs(), 0);
  CHECK_STR(counts.line(t0 + 25 * kSecond), ""); // no change: no line
  counts.add(D3DVS_VERSION(1, 1), t0 + 26 * kSecond); // a change after the 10 s: at the next tick
  CHECK_EQ(counts.dueNs(), t0 + 20 * kSecond);
  CHECK_STR(counts.line(t0 + 26 * kSecond), "[d3d9] shaders created: vs_3_0 2, ps_3_0 3, vs_2_0 1, ps_1_4 1, vs_1_1 1");
  counts.add(D3DVS_VERSION(1, 1), t0 + 27 * kSecond); // and the next 10 s after that line
  CHECK_EQ(counts.dueNs(), t0 + 36 * kSecond);
  CHECK_STR(counts.line(t0 + 30 * kSecond), "");
  CHECK_STR(counts.line(t0 + 36 * kSecond), "[d3d9] shaders created: vs_3_0 2, ps_3_0 3, vs_2_0 1, ps_1_4 1, vs_1_1 2");

  /* a word that isn't a version, and the tokens past kShaderTokens as "other" */
  ShaderCounts many;
  many.add(0x12345678u, kSecond);
  for (uint32_t i = 0; i < kShaderTokens + 3; i++)
    many.add(D3DPS_VERSION(1, 0) + i, kSecond);
  const std::string line = many.line(kSecond + kPeriodNs);
  CHECK(line.find("0x12345678 1, other 4") != std::string::npos);
  CHECK(line.rfind("[d3d9] shaders created: ps_1_30 1, ps_1_29 1,", 0) == 0);
}

} // namespace

int
main() {
  TestTables();
  TestCheckArgs();
  TestCheckLog();
  TestCapsLines();
  TestShaderCounts();
  std::printf("test_d3d9_caps_log: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
