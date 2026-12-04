// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 16 (d3d9/d3d9_bump_luminance.hpp): L6V5U5 and X8L8V8U8 converted to
// RGBA16Snorm (U, V, L, 1). Every L6V5U5 texel and every X8L8V8U8 U/V/L value against a
// double-precision reference; the bit layout (U low, then V, then L; X ignored); the sign of U and
// V (the most negative value clamped to -1) and L unsigned; regions with padded pitches and
// slices; the refusals; the created line and its once-per-format limit; the format numbers
// against the MinGW-w64 d3d9.h.

#include "test_common.hpp"

#include "d3d9_bump_luminance.hpp"

#include <d3d9.h>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace dxmt::d9bump;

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

/* the reference: x / max clamped to [-1, 1], to the nearest snorm16 */
int16_t
Reference(int x, int max) {
  double f = double(x) / double(max);
  if (f < -1.0)
    f = -1.0;
  if (f > 1.0)
    f = 1.0;
  return int16_t(std::lround(f * 32767.0));
}

void
TestFormats() {
  CHECK_EQ(kFormatL6V5U5, uint32_t(D3DFMT_L6V5U5));
  CHECK_EQ(kFormatX8L8V8U8, uint32_t(D3DFMT_X8L8V8U8));
  CHECK(KindOf(D3DFMT_L6V5U5) == Kind::L6V5U5);
  CHECK(KindOf(D3DFMT_X8L8V8U8) == Kind::X8L8V8U8);
  CHECK(KindOf(D3DFMT_V8U8) == Kind::None);
  CHECK(KindOf(D3DFMT_Q8W8V8U8) == Kind::None);
  CHECK(KindOf(D3DFMT_Q16W16V16U16) == Kind::None);
  CHECK(KindOf(D3DFMT_A8R8G8B8) == Kind::None);
  CHECK(IsBumpLuminanceFormat(D3DFMT_L6V5U5) && IsBumpLuminanceFormat(D3DFMT_X8L8V8U8));
  CHECK(!IsBumpLuminanceFormat(D3DFMT_V16U16));
  CHECK_EQ(SourceBytes(Kind::L6V5U5), 2u);
  CHECK_EQ(SourceBytes(Kind::X8L8V8U8), 4u);
  CHECK_EQ(SourceBytes(Kind::None), 0u);
  CHECK_STR(FormatName(Kind::L6V5U5), "L6V5U5");
  CHECK_STR(FormatName(Kind::X8L8V8U8), "X8L8V8U8");
}

uint16_t
L6V5U5(int u, int v, int l) {
  return uint16_t(((l & 63) << 10) | ((v & 31) << 5) | (u & 31));
}

void
TestL6V5U5() {
  int16_t t[4];
  auto convert = [&](uint16_t texel) {
    uint8_t bytes[2] = {uint8_t(texel & 0xff), uint8_t(texel >> 8)};
    ConvertTexel(Kind::L6V5U5, bytes, t);
  };

  convert(L6V5U5(0, 0, 0));
  CHECK(t[0] == 0 && t[1] == 0 && t[2] == 0 && t[3] == 32767);
  convert(L6V5U5(15, 15, 63)); // the largest: all +1
  CHECK(t[0] == 32767 && t[1] == 32767 && t[2] == 32767 && t[3] == 32767);
  convert(L6V5U5(-15, -15, 0));
  CHECK(t[0] == -32767 && t[1] == -32767 && t[2] == 0);
  convert(L6V5U5(-16, -16, 0)); // the most negative is clamped to -1
  CHECK(t[0] == -32767 && t[1] == -32767);
  convert(L6V5U5(-1, 1, 1));
  CHECK(t[0] == Reference(-1, 15) && t[1] == Reference(1, 15) && t[2] == Reference(1, 63));
  CHECK(t[0] == -2184 && t[1] == 2184 && t[2] == 520);
  convert(L6V5U5(0, 0, 32)); // L's top bit is magnitude, not sign
  CHECK(t[2] == 16644 && t[2] > 0);
  convert(L6V5U5(15, -16, 63)); // each field in its own bits
  CHECK(t[0] == 32767 && t[1] == -32767 && t[2] == 32767);
  convert(uint16_t(1u << 4)); // bit 4 is U's sign
  CHECK(t[0] == Reference(-16, 15) && t[1] == 0 && t[2] == 0);
  convert(uint16_t(1u << 9)); // bit 9 is V's sign
  CHECK(t[0] == 0 && t[1] == Reference(-16, 15) && t[2] == 0);
  convert(uint16_t(1u << 15)); // bit 15 is L's top bit
  CHECK(t[0] == 0 && t[1] == 0 && t[2] == Reference(32, 63));

  /* every texel */
  unsigned bad = 0;
  for (uint32_t texel = 0; texel < 65536; texel++) {
    convert(uint16_t(texel));
    const int u = int(texel & 31) - ((texel & 16) ? 32 : 0);
    const int v = int((texel >> 5) & 31) - ((texel & (16u << 5)) ? 32 : 0);
    const int l = int(texel >> 10);
    if (t[0] != Reference(u, 15) || t[1] != Reference(v, 15) || t[2] != Reference(l, 63) || t[3] != 32767)
      bad++;
  }
  CHECK_EQ(bad, 0u);
}

void
TestX8L8V8U8() {
  int16_t t[4];
  auto convert = [&](int u, int v, int l, int x) {
    uint8_t bytes[4] = {uint8_t(u), uint8_t(v), uint8_t(l), uint8_t(x)};
    ConvertTexel(Kind::X8L8V8U8, bytes, t);
  };

  convert(0, 0, 0, 0);
  CHECK(t[0] == 0 && t[1] == 0 && t[2] == 0 && t[3] == 32767);
  convert(127, 127, 255, 0xAB); // X ignored
  CHECK(t[0] == 32767 && t[1] == 32767 && t[2] == 32767 && t[3] == 32767);
  convert(-127, -127, 0, 0xFF);
  CHECK(t[0] == -32767 && t[1] == -32767 && t[2] == 0 && t[3] == 32767);
  convert(-128, -128, 0, 0); // clamped to -1
  CHECK(t[0] == -32767 && t[1] == -32767);
  convert(0, 0, 128, 0); // L 128 is +0.502, not negative
  CHECK(t[2] == Reference(128, 255) && t[2] > 0);
  convert(1, -1, 1, 0);
  CHECK(t[0] == Reference(1, 127) && t[1] == Reference(-1, 127) && t[2] == Reference(1, 255));
  convert(0x80, 0x7F, 0, 0); // U in byte 0, V in byte 1
  CHECK(t[0] == -32767 && t[1] == 32767);

  /* every U and V, and every L */
  unsigned bad = 0;
  for (int u = -128; u < 128; u++)
    for (int v = -128; v < 128; v++) {
      convert(u, v, 200, 0x5A);
      if (t[0] != Reference(u, 127) || t[1] != Reference(v, 127) || t[2] != Reference(200, 255) || t[3] != 32767)
        bad++;
    }
  for (int l = 0; l < 256; l++) {
    convert(-5, 7, l, 0xFF);
    if (t[2] != Reference(l, 255) || t[0] != Reference(-5, 127) || t[1] != Reference(7, 127))
      bad++;
  }
  CHECK_EQ(bad, 0u);
}

void
TestRegions() {
  /* 3x2 L6V5U5, the program's rows 8 bytes apart (2 bytes of padding), into rows of 3 * 8 bytes */
  std::vector<uint8_t> src(8 * 2, 0xEE);
  const uint16_t texels[2][3] = {{L6V5U5(1, 2, 3), L6V5U5(-1, -2, 4), L6V5U5(15, -16, 63)},
                                 {L6V5U5(0, 0, 0), L6V5U5(7, 7, 7), L6V5U5(-8, 8, 31)}};
  for (int y = 0; y < 2; y++)
    for (int x = 0; x < 3; x++) {
      src[y * 8 + x * 2] = uint8_t(texels[y][x] & 0xff);
      src[y * 8 + x * 2 + 1] = uint8_t(texels[y][x] >> 8);
    }
  std::vector<int16_t> dst(3 * 4 * 2, 0x1111);
  CHECK(ConvertRegion(Kind::L6V5U5, src.data(), 8, 0, dst.data(), 24, 3, 2, 1));
  bool all = true;
  for (int y = 0; y < 2; y++)
    for (int x = 0; x < 3; x++) {
      int16_t want[4];
      const uint8_t bytes[2] = {uint8_t(texels[y][x] & 0xff), uint8_t(texels[y][x] >> 8)};
      ConvertTexel(Kind::L6V5U5, bytes, want);
      all &= std::memcmp(&dst[(y * 3 + x) * 4], want, sizeof(want)) == 0;
    }
  CHECK(all);

  /* two slices of 2x1 X8L8V8U8, slices 16 bytes apart (the second row of each skipped), into a
     padded destination pitch: the padding is left alone */
  std::vector<uint8_t> vol(32, 0);
  const uint8_t a[4] = {0x01, 0xFF, 0x80, 0x00}, b[4] = {0x81, 0x7F, 0x00, 0x00};
  std::memcpy(&vol[0], a, 4);
  std::memcpy(&vol[4], b, 4);
  std::memcpy(&vol[16], b, 4);
  std::memcpy(&vol[20], a, 4);
  std::vector<uint8_t> out(2 * 24, 0xCC);
  CHECK(ConvertRegion(Kind::X8L8V8U8, vol.data(), 8, 16, out.data(), 24, 2, 1, 2));
  int16_t ta[4], tb[4];
  ConvertTexel(Kind::X8L8V8U8, a, ta);
  ConvertTexel(Kind::X8L8V8U8, b, tb);
  CHECK(std::memcmp(&out[0], ta, 8) == 0 && std::memcmp(&out[8], tb, 8) == 0);
  CHECK(std::memcmp(&out[24], tb, 8) == 0 && std::memcmp(&out[32], ta, 8) == 0);
  CHECK(out[16] == 0xCC && out[23] == 0xCC && out[40] == 0xCC); // padding untouched

  /* refusals */
  CHECK(!ConvertRegion(Kind::None, src.data(), 8, 0, dst.data(), 24, 3, 2, 1));
  CHECK(!ConvertRegion(Kind::L6V5U5, src.data(), 5, 0, dst.data(), 24, 3, 2, 1)); // row of 6 bytes
  CHECK(!ConvertRegion(Kind::L6V5U5, src.data(), 8, 0, dst.data(), 23, 3, 2, 1)); // row of 24 bytes
  CHECK(!ConvertRegion(Kind::L6V5U5, nullptr, 8, 0, dst.data(), 24, 3, 2, 1));
}

void
TestCreatedLine() {
  CHECK_STR(CreatedLine(Kind::L6V5U5, 256, 256, 9, false),
            "[d3d9] bump-luminance format L6V5U5 created (256x256, 9 levels)");
  CHECK_STR(CreatedLine(Kind::X8L8V8U8, 64, 64, 1, true),
            "[d3d9] bump-luminance format X8L8V8U8 created (64x64 cube, 1 level)");
  CreatedOnce once;
  CHECK(once.first(Kind::L6V5U5));
  CHECK(!once.first(Kind::L6V5U5));
  CHECK(once.first(Kind::X8L8V8U8));
  CHECK(!once.first(Kind::X8L8V8U8));
  CHECK(!once.first(Kind::L6V5U5));
}

} // namespace

int
main() {
  TestFormats();
  TestL6V5U5();
  TestX8L8V8U8();
  TestRegions();
  TestCreatedLine();
  std::printf("test_d3d9_bump_luminance: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
