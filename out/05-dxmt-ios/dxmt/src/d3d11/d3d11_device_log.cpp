// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 95: the process's first-lines limiter (d3d11_device_log.hpp) and its writer.

#include "d3d11_device_log.hpp"

#include "log/log.hpp"

namespace dxmt::d11log {

FirstLines &
ProcessFirstLines() {
  static FirstLines lines;
  return lines;
}

void
Write(bool warn, const std::string &line) {
  if (warn)
    Logger::warn(line);
  else
    Logger::info(line);
}

} // namespace dxmt::d11log
