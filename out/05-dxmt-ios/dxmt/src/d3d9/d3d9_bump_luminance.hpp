// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 16: the two bump-map formats with luminance, offered as texture and cube
// texture the way a GeForce 8 driver offers them. Metal has no format that mixes signed and
// unsigned channels, so both live in RGBA16Snorm and each upload is converted:
//   D3DFMT_L6V5U5 (61), 16 bits, named from the most significant bit:
//     bits 15-10 L, 6-bit unsigned; bits 9-5 V, 5-bit signed; bits 4-0 U, 5-bit signed.
//   D3DFMT_X8L8V8U8 (62), 32 bits:
//     bits 31-24 X (ignored); bits 23-16 L, 8-bit unsigned; bits 15-8 V, 8-bit signed;
//     bits 7-0 U, 8-bit signed.
// Sampled, a bump-luminance texel reads (U, V, L, 1): U and V in .r/.g, L in .b, which is where
// D3DTOP_BUMPENVMAPLUMINANCE takes the luminance from, and 1 in .a. A signed n-bit value s
// becomes s / (2^(n-1) - 1), its most negative value clamped to -1; an unsigned m-bit value l
// becomes l / (2^m - 1). Each is then written as the nearest RGBA16Snorm value.
//
// The texture's dxmt::Texture carries the kind (uploadConversion), so every upload path converts
// and the GPU copy, which isn't in the program's layout, is never read back into the mirror.
// Pure: no Windows or Metal type (tests/test_d3d9_bump_luminance.cpp).

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace dxmt::d9bump {

constexpr uint32_t kFormatL6V5U5 = 61;   // D3DFMT_L6V5U5
constexpr uint32_t kFormatX8L8V8U8 = 62; // D3DFMT_X8L8V8U8

/* The upload conversion a texture's dxmt::Texture carries (0: none) */
enum class Kind : uint32_t {
  None = 0,
  L6V5U5 = 1,
  X8L8V8U8 = 2,
};

constexpr uint32_t kTexelBytes = 8; // RGBA16Snorm

inline Kind
KindOf(uint32_t d3d_format) {
  switch (d3d_format) {
  case kFormatL6V5U5: return Kind::L6V5U5;
  case kFormatX8L8V8U8: return Kind::X8L8V8U8;
  default: return Kind::None;
  }
}

inline bool
IsBumpLuminanceFormat(uint32_t d3d_format) {
  return KindOf(d3d_format) != Kind::None;
}

/* The program's bytes per texel */
inline uint32_t
SourceBytes(Kind kind) {
  switch (kind) {
  case Kind::L6V5U5: return 2;
  case Kind::X8L8V8U8: return 4;
  case Kind::None: break;
  }
  return 0;
}

inline const char *
FormatName(Kind kind) {
  switch (kind) {
  case Kind::L6V5U5: return "L6V5U5";
  case Kind::X8L8V8U8: return "X8L8V8U8";
  case Kind::None: break;
  }
  return "?";
}

/* x / max to snorm16, rounded to nearest (max is odd, so no value falls halfway) */
inline int16_t
ToSnorm16(int32_t x, int32_t max) {
  if (x < -max)
    x = -max;
  if (x > max)
    x = max;
  const int32_t scaled = x * 32767;
  return static_cast<int16_t>((scaled + (scaled >= 0 ? max / 2 : -(max / 2))) / max);
}

/* A signed `bits`-bit two's-complement field, sign-extended */
inline int32_t
SignedField(uint32_t value, unsigned shift, unsigned bits) {
  const uint32_t field = (value >> shift) & ((1u << bits) - 1u);
  const uint32_t sign = 1u << (bits - 1u);
  return static_cast<int32_t>(field ^ sign) - static_cast<int32_t>(sign);
}

inline int32_t
UnsignedField(uint32_t value, unsigned shift, unsigned bits) {
  return static_cast<int32_t>((value >> shift) & ((1u << bits) - 1u));
}

/* One texel of the program's layout (little-endian) to (U, V, L, 1) in snorm16 */
inline void
ConvertTexel(Kind kind, const uint8_t *src, int16_t out[4]) {
  int32_t u = 0, v = 0, l = 0, umax = 1, lmax = 1;
  if (kind == Kind::L6V5U5) {
    const uint32_t t = uint32_t(src[0]) | (uint32_t(src[1]) << 8);
    u = SignedField(t, 0, 5);
    v = SignedField(t, 5, 5);
    l = UnsignedField(t, 10, 6);
    umax = 15;
    lmax = 63;
  } else if (kind == Kind::X8L8V8U8) {
    const uint32_t t = uint32_t(src[0]) | (uint32_t(src[1]) << 8) | (uint32_t(src[2]) << 16) | (uint32_t(src[3]) << 24);
    u = SignedField(t, 0, 8);
    v = SignedField(t, 8, 8);
    l = UnsignedField(t, 16, 8);
    umax = 127;
    lmax = 255;
  }
  out[0] = ToSnorm16(u, umax);
  out[1] = ToSnorm16(v, umax);
  out[2] = ToSnorm16(l, lmax);
  out[3] = 32767;
}

/* A region: `depth` slices of `height` rows of `width` texels, the program's rows `src_pitch`
   apart and its slices `src_slice_pitch` apart (0: height * src_pitch), into tightly packed
   RGBA16Snorm rows `dst_pitch` apart and slices dst_pitch * height apart. False for no kind, a
   source pitch too small for a row, or a destination pitch too small. */
inline bool
ConvertRegion(Kind kind, const void *src, uint32_t src_pitch, uint32_t src_slice_pitch, void *dst, uint32_t dst_pitch,
              uint32_t width, uint32_t height, uint32_t depth) {
  const uint32_t bytes = SourceBytes(kind);
  if (!bytes || !src || !dst || src_pitch < width * bytes || dst_pitch < width * kTexelBytes)
    return false;
  const size_t slice_in = src_slice_pitch ? src_slice_pitch : size_t(src_pitch) * height;
  const size_t slice_out = size_t(dst_pitch) * height;
  for (uint32_t z = 0; z < (depth ? depth : 1u); z++)
    for (uint32_t y = 0; y < height; y++) {
      const uint8_t *in = static_cast<const uint8_t *>(src) + z * slice_in + size_t(y) * src_pitch;
      uint8_t *row = static_cast<uint8_t *>(dst) + z * slice_out + size_t(y) * dst_pitch;
      for (uint32_t x = 0; x < width; x++) {
        int16_t texel[4];
        ConvertTexel(kind, in + size_t(x) * bytes, texel);
        std::memcpy(row + size_t(x) * kTexelBytes, texel, sizeof(texel));
      }
    }
  return true;
}

/* "[d3d9] bump-luminance format L6V5U5 created (256x256, 9 levels)" (", cube" after the size for a
   cube texture) */
inline std::string
CreatedLine(Kind kind, uint32_t width, uint32_t height, uint32_t levels, bool cube) {
  return std::string("[d3d9] bump-luminance format ") + FormatName(kind) + " created (" + std::to_string(width) + "x" +
         std::to_string(height) + (cube ? " cube" : "") + ", " + std::to_string(levels) +
         (levels == 1 ? " level)" : " levels)");
}

/* true the first time per kind (per process) */
class CreatedOnce {
public:
  bool
  first(Kind kind) {
    const unsigned bit = 1u << static_cast<uint32_t>(kind);
    return !(seen_.fetch_or(bit, std::memory_order_relaxed) & bit);
  }

private:
  std::atomic<unsigned> seen_{0};
};

} // namespace dxmt::d9bump
