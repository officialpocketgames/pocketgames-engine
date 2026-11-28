// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 8: the adapter identity Direct3D 9 reports
// (dxmt/src/d3d9/d3d9_adapter_identity.hpp): the NVIDIA default; PG_D3D9_ADAPTER's
// <vendor hex>:<device hex>:<description> parsed; `metal`; malformed values ignored with their
// line; the driver version; the identity line.

#include "test_common.hpp"

#include "d3d9_adapter_identity.hpp"

#include <string>

namespace {

using namespace dxmt::d9adapter;

void
TestDefault() {
  bool malformed = true;
  Identity id = Choose(nullptr, "Apple A17 Pro GPU", &malformed);
  CHECK(!malformed);
  CHECK_EQ(id.vendor, 0x10DEu);
  CHECK_EQ(id.device, 0x0402u);
  CHECK(id.description == "NVIDIA GeForce 8600 GT");
  CHECK(id.source == Source::Default);
  CHECK(Line(id) == "[d3d9] adapter identity 10de:0402 \"NVIDIA GeForce 8600 GT\" (default)");
  // 9.18.13.4144: HighPart 0x00090012, LowPart 0x000D1030
  CHECK_EQ(uint64_t(DriverVersionQuad(id)), 0x00090012000D1030ull);
  // an empty value is unset too
  id = Choose("", "Apple A17 Pro GPU", &malformed);
  CHECK(!malformed && id.source == Source::Default && id.vendor == 0x10DEu);
}

void
TestEnv() {
  bool malformed = true;
  Identity id = Choose("1002:6779:AMD Radeon HD 6450", "Apple GPU", &malformed);
  CHECK(!malformed);
  CHECK_EQ(id.vendor, 0x1002u);
  CHECK_EQ(id.device, 0x6779u);
  CHECK(id.description == "AMD Radeon HD 6450");
  CHECK(id.source == Source::Env);
  CHECK_EQ(DriverVersionQuad(id), INT64_MAX);
  CHECK(Line(id) == "[d3d9] adapter identity 1002:6779 \"AMD Radeon HD 6450\" (env)");
  // 0x prefixes, upper case, short IDs, colons in the description
  id = Choose("0x10DE:0x5e2:NVIDIA: GeForce GTX 260", "Apple GPU", &malformed);
  CHECK(!malformed);
  CHECK_EQ(id.vendor, 0x10DEu);
  CHECK_EQ(id.device, 0x05E2u);
  CHECK(id.description == "NVIDIA: GeForce GTX 260");
  CHECK(Line(id) == "[d3d9] adapter identity 10de:05e2 \"NVIDIA: GeForce GTX 260\" (env)");
  // a description longer than the field keeps 511 bytes
  std::string longer = "8086:0046:" + std::string(600, 'x');
  id = Choose(longer.c_str(), "Apple GPU", &malformed);
  CHECK(!malformed);
  CHECK_EQ(id.description.size(), kMaxDescription);
}

void
TestMetal() {
  bool malformed = true;
  Identity id = Choose("metal", "Apple A17 Pro GPU", &malformed);
  CHECK(!malformed);
  CHECK_EQ(id.vendor, 0x106Bu);
  CHECK_EQ(id.device, 1u);
  CHECK(id.description == "Apple A17 Pro GPU");
  CHECK(id.source == Source::Metal);
  CHECK_EQ(DriverVersionQuad(id), INT64_MAX); // today's newest-driver value
  CHECK(Line(id) == "[d3d9] adapter identity 106b:0001 \"Apple A17 Pro GPU\" (metal)");
  CHECK(Choose("METAL", "Apple GPU", &malformed).source == Source::Metal);
}

void
TestMalformed() {
  const char *bad[] = {
      "nvidia",          // neither form
      "10de:0402",       // no description
      "10de:0402:",      // an empty description
      "10de0402:x",      // one colon
      "10de1:0402:x",    // five digits
      "10dg:0402:x",     // not hex
      ":0402:x",         // no vendor
      "10de::x",         // no device
      "0x:0402:x",       // a prefix alone
      "metals",          // not `metal`
  };
  for (const char *value : bad) {
    bool malformed = false;
    Identity id = Choose(value, "Apple GPU", &malformed);
    CHECK(malformed);
    CHECK(id.source == Source::Default);
    CHECK_EQ(id.vendor, 0x10DEu);
    CHECK_EQ(id.device, 0x0402u);
  }
  CHECK(
      MalformedLine("10de:0402") ==
      "[d3d9] PG_D3D9_ADAPTER \"10de:0402\" is neither <vendor hex>:<device hex>:<description> nor metal; ignored"
  );
}

void
TestHex() {
  uint32_t v = 0;
  CHECK(ParseHex16("0", &v) && v == 0);
  CHECK(ParseHex16("ffff", &v) && v == 0xFFFF);
  CHECK(ParseHex16("0XaB", &v) && v == 0xAB);
  CHECK(!ParseHex16("", &v));
  CHECK(!ParseHex16("12345", &v));
  CHECK(!ParseHex16("-1", &v));
}

/* Spec 07 clarification 14: the depth formats per identity, and the choice's line */
void
TestDepthFormats() {
  CHECK(DepthVendorOf(kNvidiaVendor) == DepthVendor::Nvidia);
  CHECK(DepthVendorOf(0x1002) == DepthVendor::Ati);
  CHECK(DepthVendorOf(kAppleVendor) == DepthVendor::Other);
  CHECK(DepthVendorOf(0x8086) == DepthVendor::Other);
  /* the default identity is the NVIDIA one; PG_D3D9_ADAPTER can name an ATI card */
  bool malformed = true;
  CHECK(DepthVendorOf(Choose(nullptr, "Apple GPU", &malformed).vendor) == DepthVendor::Nvidia);
  CHECK(DepthVendorOf(Choose("1002:9442:ATI Radeon HD 4850", "Apple GPU", &malformed).vendor) == DepthVendor::Ati);
  CHECK(!malformed);
  CHECK(DepthVendorOf(Choose("metal", "Apple GPU", &malformed).vendor) == DepthVendor::Other);

  const uint32_t d24s8 = 75, d16 = 80, d24x8 = 77, d32f = 82;
  /* NVIDIA: INTZ yes, DF16 / DF24 no (ATI's), D15S1 / D24X4S4 no (not stored exactly) */
  CHECK(DepthFormatOffered(DepthVendor::Nvidia, kFormatINTZ));
  CHECK(!DepthFormatOffered(DepthVendor::Nvidia, kFormatDF16));
  CHECK(!DepthFormatOffered(DepthVendor::Nvidia, kFormatDF24));
  CHECK(!DepthFormatOffered(DepthVendor::Nvidia, kFormatD15S1));
  CHECK(!DepthFormatOffered(DepthVendor::Nvidia, kFormatD24X4S4));
  /* ATI: DF16 / DF24 yes, INTZ yes */
  CHECK(DepthFormatOffered(DepthVendor::Ati, kFormatDF16));
  CHECK(DepthFormatOffered(DepthVendor::Ati, kFormatDF24));
  CHECK(DepthFormatOffered(DepthVendor::Ati, kFormatINTZ));
  CHECK(!DepthFormatOffered(DepthVendor::Ati, kFormatD15S1));
  CHECK(!DepthFormatOffered(DepthVendor::Ati, kFormatD24X4S4));
  /* any other identity: as before but the two inexact ones */
  CHECK(DepthFormatOffered(DepthVendor::Other, kFormatDF16) && DepthFormatOffered(DepthVendor::Other, kFormatDF24));
  CHECK(!DepthFormatOffered(DepthVendor::Other, kFormatD15S1));
  /* the plain depth formats: every identity */
  for (DepthVendor v : {DepthVendor::Nvidia, DepthVendor::Ati, DepthVendor::Other})
    for (uint32_t f : {d24s8, d16, d24x8, d32f})
      CHECK(DepthFormatOffered(v, f));
  /* RAWZ isn't in this policy: the frontend never makes it, so the format checks refuse it */
  CHECK(kFormatRAWZ == FourCC('R', 'A', 'W', 'Z'));

  CHECK(DepthChoiceLine(DepthVendor::Nvidia) ==
        "[d3d9] depth formats for the NVIDIA identity: INTZ offered; DF16, DF24 refused (ATI's); RAWZ refused (not "
        "made); D15S1, D24X4S4 refused (not stored exactly)");
  CHECK(DepthChoiceLine(DepthVendor::Ati) ==
        "[d3d9] depth formats for the ATI identity: INTZ offered; DF16, DF24 offered; RAWZ refused (not made); "
        "D15S1, D24X4S4 refused (not stored exactly)");
  CHECK(DepthChoiceLine(DepthVendor::Other).rfind("[d3d9] depth formats for this identity: INTZ offered; DF16, "
                                                  "DF24 offered;",
                                                  0) == 0);
}

} // namespace

int
main() {
  TestDefault();
  TestEnv();
  TestMetal();
  TestMalformed();
  TestHex();
  TestDepthFormats();
  return TestSummary("test_d3d9_adapter");
}
