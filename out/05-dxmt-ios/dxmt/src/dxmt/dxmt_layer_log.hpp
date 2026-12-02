// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 99: every layer size DXMT reads, with where it came from. The presenter reads the
// CAMetalLayer's properties when it is made (the swap chain's creation), before DXMT sets the
// drawable size; until something sets it, Core Animation answers the layer's bounds times its
// contents scale. The line gives what was read, so a start where the app's game view had another
// size or scale at that moment shows. The first kLayerLines reads per process are logged.
//
// The line is pure (tests/test_display_log.cpp); NoteLayerRead writes it through the logger of the
// DLL that includes it.

#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace dxmt::layerlog {

constexpr unsigned kLayerLines = 20;

/* "3", "2.5", "1": a contents scale */
inline std::string
ScaleText(double scale) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.4g", scale);
  return text;
}

/* "[dxmt] layer size read at <where>: drawable 3840x2160, contents scale 3 (3840x2160 over 3 =
   1280x720 points)"; a drawable of 0 in either dimension says so, and no points are given when
   the scale is 0 */
inline std::string
LayerReadLine(const std::string &where, double drawable_width, double drawable_height, double contents_scale) {
  auto pixels = [](double v) { return std::to_string(v > 0 ? uint64_t(std::llround(v)) : 0); };
  std::string line = "[dxmt] layer size read at " + where + ": drawable " + pixels(drawable_width) + "x" +
                     pixels(drawable_height) + ", contents scale " + ScaleText(contents_scale);
  if (drawable_width <= 0 || drawable_height <= 0)
    line += " (no drawable size)";
  else if (contents_scale > 0)
    line += " (" + pixels(drawable_width / contents_scale) + "x" + pixels(drawable_height / contents_scale) +
            " points)";
  return line;
}

/* true for the first kLayerLines takes. Thread-safe. */
class LayerLineLimit {
public:
  bool
  take() {
    return seen_.fetch_add(1, std::memory_order_relaxed) < kLayerLines;
  }

private:
  std::atomic<unsigned> seen_{0};
};

} // namespace dxmt::layerlog

#ifndef DXMT_LAYER_LOG_PURE
#include "log/log.hpp"

namespace dxmt::layerlog {

inline void
NoteLayerRead(const char *where, double drawable_width, double drawable_height, double contents_scale) {
  static LayerLineLimit limit;
  if (!limit.take())
    return;
  Logger::info(LayerReadLine(where, drawable_width, drawable_height, contents_scale));
}

} // namespace dxmt::layerlog
#endif
