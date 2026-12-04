// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 8: the adapter identity Direct3D 9 reports
// (dxmt/src/d3d9/d3d9_adapter_identity.hpp): the NVIDIA default; PG_D3D9_ADAPTER's
// <vendor hex>:<device hex>:<description> parsed; `metal`; malformed values ignored with their
// line; the driver version; the identity line. Spec 07 clarification 17: the driver name,
// subsystem and revision per identity (NVIDIA default and from PG_D3D9_ADAPTER, ATI, metal,
// another vendor) in a 32-bit and a 64-bit program; DeclTypes without UDEC3 and DEC3N for NVIDIA
// only; the line with both.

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
  CHECK(Line(id, true) == "[d3d9] adapter identity 10de:0402 \"NVIDIA GeForce 8600 GT\" (default); driver "
                          "nvd3dum.dll, subsystem 0x040210DE, revision 0xA1; DeclTypes 0x0000033F (no UDEC3, DEC3N)");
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
  CHECK(Line(id, true) == "[d3d9] adapter identity 1002:6779 \"AMD Radeon HD 6450\" (env); driver aticfx32.dll, "
                          "subsystem 0x00000000, revision 0x00; DeclTypes 0x000003FF");
  // 0x prefixes, upper case, short IDs, colons in the description
  id = Choose("0x10DE:0x5e2:NVIDIA: GeForce GTX 260", "Apple GPU", &malformed);
  CHECK(!malformed);
  CHECK_EQ(id.vendor, 0x10DEu);
  CHECK_EQ(id.device, 0x05E2u);
  CHECK(id.description == "NVIDIA: GeForce GTX 260");
  CHECK(Line(id, false) == "[d3d9] adapter identity 10de:05e2 \"NVIDIA: GeForce GTX 260\" (env); driver "
                           "nvd3dumx.dll, subsystem 0x05E210DE, revision 0xA1; DeclTypes 0x0000033F (no UDEC3, DEC3N)");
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
  CHECK(Line(id, true) == "[d3d9] adapter identity 106b:0001 \"Apple A17 Pro GPU\" (metal); driver DXMT (Metal), "
                          "subsystem 0x00000000, revision 0x00; DeclTypes 0x000003FF");
  CHECK(Choose("METAL", "Apple GPU", &malformed).source == Source::Metal);
}

/* Spec 07 clarification 17: the driver fields and DeclTypes per identity and bitness */
void
TestDriverIdentity() {
  bool malformed = false;
  const Identity nvidia = Choose(nullptr, "Apple GPU", &malformed);
  DriverIdentity d = DriverIdentityOf(nvidia, true);
  CHECK(std::string(d.driver) == "nvd3dum.dll");
  CHECK_EQ(d.subsys, 0x040210DEu); // an NVIDIA board of device 0x0402
  CHECK_EQ(d.revision, 0xA1u);
  d = DriverIdentityOf(nvidia, false); // a 64-bit program's NVIDIA driver
  CHECK(std::string(d.driver) == "nvd3dumx.dll");
  CHECK_EQ(d.subsys, 0x040210DEu);
  CHECK_EQ(DeclTypesFor(nvidia.vendor), 0x33Fu);
  CHECK((DeclTypesFor(nvidia.vendor) & (kDeclTypeUdec3 | kDeclTypeDec3n)) == 0);

  /* an NVIDIA identity from PG_D3D9_ADAPTER: its own device in the subsystem */
  const Identity gtx = Choose("10de:0611:NVIDIA GeForce 8800 GT", "Apple GPU", &malformed);
  d = DriverIdentityOf(gtx, true);
  CHECK(std::string(d.driver) == "nvd3dum.dll" && d.subsys == 0x061110DEu && d.revision == 0xA1u);
  CHECK_EQ(DeclTypesFor(gtx.vendor), 0x33Fu);

  const Identity ati = Choose("1002:9442:ATI Radeon HD 4850", "Apple GPU", &malformed);
  d = DriverIdentityOf(ati, true);
  CHECK(std::string(d.driver) == "aticfx32.dll" && d.subsys == 0u && d.revision == 0u);
  CHECK(std::string(DriverIdentityOf(ati, false).driver) == "aticfx64.dll");
  CHECK_EQ(DeclTypesFor(ati.vendor), 0x3FFu); // ATI's drivers report UDEC3 and DEC3N

  const Identity metal = Choose("metal", "Apple A17 Pro GPU", &malformed);
  d = DriverIdentityOf(metal, true);
  CHECK(std::string(d.driver) == "DXMT (Metal)" && d.subsys == 0u && d.revision == 0u); // as before
  CHECK(std::string(DriverIdentityOf(metal, false).driver) == "DXMT (Metal)");
  CHECK_EQ(DeclTypesFor(metal.vendor), 0x3FFu);

  const Identity intel = Choose("8086:0046:Intel HD Graphics", "Apple GPU", &malformed);
  d = DriverIdentityOf(intel, true);
  CHECK(std::string(d.driver) == "DXMT (Metal)" && d.subsys == 0u && d.revision == 0u);
  CHECK_EQ(DeclTypesFor(intel.vendor), 0x3FFu);
  CHECK(Line(intel, false) == "[d3d9] adapter identity 8086:0046 \"Intel HD Graphics\" (env); driver DXMT (Metal), "
                              "subsystem 0x00000000, revision 0x00; DeclTypes 0x000003FF");

  /* the bits named, and every other type kept */
  CHECK_EQ(kDeclTypeUdec3, 0x40u);
  CHECK_EQ(kDeclTypeDec3n, 0x80u);
  CHECK_EQ(DeclTypesFor(kNvidiaVendor) | kDeclTypeUdec3 | kDeclTypeDec3n, kDeclTypesAll);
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
  TestDriverIdentity();
  return TestSummary("test_d3d9_adapter");
}
