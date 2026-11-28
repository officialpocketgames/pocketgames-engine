// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 clarification 63 (DXMT_D11_CALL_STATS): the counter table and its report
// (dxmt/src/d3d11/d3d11_call_stats_table.hpp) with a fake clock: the switch's values, ranking
// with ties by name, rates, per-Present figures, the reset, fewer than 16 methods, "no Present",
// the def: mark, level 2's times, the work, pass and cut lines, round 18's query and child-call
// lines (item 83), and every line under the logger's cap with eight-digit rates. That every method is counted once is checked by
// check-d3d11-call-sites.sh and test_d3d11_call_list.c.

#include "test_common.hpp"

#include "d3d11_call_stats_table.hpp"
#include "log/log_cap.hpp"

#include <string>
#include <vector>

namespace {

using namespace dxmt;
using namespace dxmt::d11cs;

constexpr uint64_t kSecond = 1000000000ull;

bool
Contains(const std::string &s, const std::string &part) {
  return s.find(part) != std::string::npos;
}

void
TestSwitch() {
  CHECK_EQ(D11StatsSettingFromValue(nullptr).level, 0u);
  CHECK_EQ(D11StatsSettingFromValue("").level, 0u);
  CHECK_EQ(D11StatsSettingFromValue("0").level, 0u);
  CHECK(!D11StatsSettingFromValue("0").ignored);
  CHECK_EQ(D11StatsSettingFromValue("1").level, 1u);
  CHECK_EQ(D11StatsSettingFromValue("2").level, 2u);
  for (const char *bad : {"3", "12", "on", "-1", "2 "}) {
    CHECK_EQ(D11StatsSettingFromValue(bad).level, 0u);
    CHECK(D11StatsSettingFromValue(bad).ignored);
  }
}

void
TestIds() {
  CHECK_EQ(unsigned(kD11ContextMethods), 149u);
  CHECK_EQ(unsigned(kD11DeviceMethods), 69u);
  CHECK_EQ(kD11CallCount, 2u * 149 + 69 + 5);
  CHECK(std::string(kD11CallNames[kD11IdImmediate + D11X_Draw]) == "Draw");
  CHECK(std::string(kD11CallNames[kD11IdDeferred + D11X_Draw]) == "def:Draw");
  CHECK(std::string(kD11CallNames[kD11IdDevice + D11D_CreateBuffer]) == "Device::CreateBuffer");
  CHECK(std::string(kD11CallNames[kD11IdOther + D11O_SwapChain_Present]) == "SwapChain::Present");
  CHECK(std::string(kD11CallNames[kD11IdOther + D11O_Child_Release]) == "Child::Release");
  CHECK_EQ(D11ContextMethodOf(kD11IdDeferred + D11X_Map), unsigned(D11X_Map));
  CHECK_EQ(D11ContextMethodOf(kD11IdDevice), unsigned(kD11ContextMethods));
}

void
TestReport() {
  D11CallTable table;
  table.startIfIdle(5 * kSecond);
  // 10 s: 1000 draws and 500 deferred draws, a tie between two methods, 100 Presents
  for (int i = 0; i < 1000; i++)
    table.count(kD11IdImmediate + D11X_Draw);
  for (int i = 0; i < 500; i++)
    table.count(kD11IdDeferred + D11X_Draw);
  for (int i = 0; i < 200; i++) {
    table.count(kD11IdImmediate + D11X_PSSetShader);
    table.count(kD11IdImmediate + D11X_IASetInputLayout);
  }
  for (int i = 0; i < 30; i++)
    table.countOtherThread();
  for (int i = 0; i < 100; i++) {
    table.count(kD11IdOther + D11O_SwapChain_Present);
    table.countPresent();
  }
  table.work().draws = 1500;
  table.work().draws_indirect = 50;
  table.work().map_discard = 400;
  table.work().discards[1][unsigned(DiscardOutcome::NewBuffer)] = 186;
  table.work().discard_new_bytes[1] = 186 * 4096;
  table.work().repeated[D11X_IASetInputLayout] = 150;
  table.work().repeated[D11X_OMSetBlendState] = 20;
  table.work().pass_starts[unsigned(PassStart::Targets)] = 300;
  D11Passes passes;
  passes.render = 5400;
  passes.compute = 9200;
  passes.cut_would[unsigned(Cut::KeepDsv)] = 300;
  passes.bytes_avoidable = 100ull * 103 * 1024 * 1024;

  CHECK(!table.reportDue(14 * kSecond));
  CHECK(table.reportDue(15 * kSecond));
  auto lines = table.takeReport(15 * kSecond, passes, 1, 1);
  // summary, two top lines (5 methods), and the seven per-Present lines of level 1
  CHECK_EQ(lines.size(), 10u);
  CHECK(lines[0] == "d3d11 calls: 200/s, 50/s on deferred contexts, 3/s from other threads, 20.0 per Present (10 "
                    "Presents/s)");
  CHECK(lines[1] == "d3d11 calls, top 1-4: Draw 100/s (10.0/Present), def:Draw 50/s (5.0/Present), "
                    "IASetInputLayout 20/s (2.0/Present), PSSetShader 20/s (2.0/Present)");
  CHECK(lines[2] == "d3d11 calls, top 5-5: SwapChain::Present 10/s (1.0/Present)");
  // spec 05 item 95: the table's work is device 1's (work() with no device), one line for it
  CHECK(lines[3] == "d3d11 work per Present, device 1 (0 calls/s): 15.0 draws (0.5 indirect), 0.0 dispatches, maps "
                    "4.0 discard / 0.0 no-overwrite / 0.0 other, 0.0 updates, 0.0 copies, 0.0 clears, 0.0 command "
                    "lists");
  CHECK(lines[4] == "d3d11 discards per Present: 0.0 next slice, 0.0 pooled, 0.0 new buffers (0.0 KB); deferred "
                    "0.0, 0.0, 1.9 (7.4 KB)");
  CHECK(lines[5] == "d3d11 state per Present: 1.7 repeated calls (IASetInputLayout 1.5, OMSetBlendState 0.2), "
                    "tables 0.0 constant-buffer, 0.0 shader-resource, 0.0 vertex-buffer, 0.0 pipeline look-ups");
  CHECK(lines[6] == "d3d11 passes per Present: 54.0 render, 92.0 compute, 0.0 blit, 0.0 clear; folded 0.0 clears; "
                    "merged 0.0 render, 0.0 compute, 0.0 blit; started after: targets 3.0, clear 0.0, copy 0.0, "
                    "dispatch 0.0, commit 0.0, list 0.0, other 0.0");
  CHECK(lines[7] == "d3d11 cuts per Present: keep-dsv 0.0/3.0, ro-store 0.0/0.0, discard 0.0/0.0, overwrite-load "
                    "0.0/0.0; 0.0 MB avoided, 103.0 MB more with the switches on");
  // round 18 (item 83): nothing of either counted here
  CHECK(lines[8] == "d3d11 queries per Present: 0.0 GetData, 0.0 not ready, 0.0 parked (0.0 ms), 0.0 flushes");
  CHECK(lines[9] == "d3d11 child calls per Present: AddRef 0.0 (0.0 inside calls), Release 0.0 (0.0), "
                    "QueryInterface 0.0 (0.0)");

  // the table is reset and the next period starts at 15 s
  CHECK_EQ(table.countOf(kD11IdImmediate + D11X_Draw), 0u);
  CHECK_EQ(table.presents(), 0u);
  CHECK(!table.reportDue(24 * kSecond));
  CHECK(table.reportDue(25 * kSecond));

  // no Present in the period, at level 2
  table.count(kD11IdDevice + D11D_CreateBuffer);
  table.addTicks(kD11IdDevice + D11D_CreateBuffer, 48, false);
  auto quiet = table.takeReport(25 * kSecond, D11Passes{}, 2, 24000000);
  CHECK(quiet[0] == "d3d11 calls: 0/s, 0/s on deferred contexts, 0/s from other threads, no Present");
  CHECK(quiet[1] == "d3d11 calls, top 1-1: Device::CreateBuffer 0/s 2000 ns");
  CHECK(quiet.back() == "d3d11 time per Present: no Present");
  CHECK(quiet[2] == "d3d11 work per Present: no Present");
  CHECK(quiet[quiet.size() - 3] == "d3d11 queries per Present: no Present");
  CHECK(quiet[quiet.size() - 2] == "d3d11 child calls per Present: no Present");
}

void
TestCutsAndTime() {
  std::vector<uint32_t> counts(kD11CallCount, 0);
  std::vector<uint64_t> ticks(kD11CallCount, 0);
  counts[kD11IdImmediate + D11X_Draw] = 24000;
  ticks[kD11IdImmediate + D11X_Draw] = 24000ull * 12; // 0.5 us each at 24 MHz
  D11Passes passes;
  passes.cut_applied[unsigned(Cut::KeepDsv)] = 200;
  passes.cut_would[unsigned(Cut::RoStore)] = 800;
  passes.bytes_avoided = 200ull * 1024 * 1024;
  passes.bytes_avoidable = 59ull * 100 * 1024 * 1024;
  passes.encode_ns = 100ull * 8 * 1000000;
  D11Period p;
  p.counts = counts.data();
  p.ticks = ticks.data();
  p.tick_hz = 24000000;
  p.presents = 100;
  p.elapsed_ns = 10 * kSecond;
  p.passes = &passes;
  p.present_thread_ticks = 100ull * 24000 * 51; // 51 ms a Present
  p.other_thread_ticks = 0;
  p.level = 2;
  auto lines = FormatD11Report(p);
  CHECK(lines[1] == "d3d11 calls, top 1-1: Draw 2400/s (240.0/Present) 500 ns");
  CHECK(lines[lines.size() - 4] == "d3d11 cuts per Present: keep-dsv 2.0/0.0, ro-store 0.0/8.0, discard 0.0/0.0, "
                                   "overwrite-load 0.0/0.0; 2.0 MB avoided, 59.0 MB more with the switches on");
  CHECK(lines.back() == "d3d11 time per Present: 51.0 ms in calls on the presenting thread, 0.0 ms on other "
                        "threads, 8.0 ms encoding");
}

/* Round 18 (item 83): the queries and child-call lines with figures */
void
TestQueryAndChildLines() {
  std::vector<uint32_t> counts(kD11CallCount, 0);
  counts[kD11IdImmediate + D11X_GetData] = 3000;
  counts[kD11IdOther + D11O_Child_AddRef] = 900;
  counts[kD11IdOther + D11O_Child_Release] = 800;
  counts[kD11IdOther + D11O_Child_QueryInterface] = 50;
  D11Work work;
  work.query_not_ready = 2500;
  work.query_parked = 40;
  work.query_parked_ns = 40ull * 800000; // 0.8 ms each
  work.query_flushes = 20;
  work.child_inside[D11ChildIndex(D11O_Child_AddRef)] = 600;
  work.child_inside[D11ChildIndex(D11O_Child_Release)] = 500;
  work.child_inside[D11ChildIndex(D11O_Child_QueryInterface)] = 10;
  D11Period p;
  p.counts = counts.data();
  p.presents = 100;
  p.elapsed_ns = 10 * kSecond;
  p.work = &work;
  auto lines = FormatD11Report(p);
  CHECK_EQ(lines.size(), 1u + 1 + 7);
  CHECK(lines[lines.size() - 2] == "d3d11 queries per Present: 30.0 GetData, 25.0 not ready, 0.4 parked (0.3 ms), "
                                   "0.2 flushes");
  CHECK(lines.back() == "d3d11 child calls per Present: AddRef 9.0 (6.0 inside calls), Release 8.0 (5.0), "
                        "QueryInterface 0.5 (0.1)");
  // without a Present
  p.presents = 0;
  auto quiet = FormatD11Report(p);
  CHECK(quiet[quiet.size() - 2] == "d3d11 queries per Present: no Present");
  CHECK(quiet.back() == "d3d11 child calls per Present: no Present");
}

void
TestCap() {
  // every method called, eight-digit rates: every line fits the logger's cap with its prefix
  std::vector<uint32_t> counts(kD11CallCount, 0);
  std::vector<uint64_t> ticks(kD11CallCount, 0);
  for (unsigned i = 0; i < kD11CallCount; i++) {
    counts[i] = 4000000000u - i;
    ticks[i] = uint64_t(counts[i]) * 1000;
  }
  D11Work work;
  work.draws = 4000000000u;
  for (auto &r : work.repeated)
    r = 4000000000u;
  for (auto &s : work.pass_starts)
    s = 4000000000u;
  work.query_not_ready = work.query_parked = work.query_flushes = 4000000000u;
  work.query_parked_ns = ~0ull >> 8;
  for (auto &c : work.child_inside)
    c = 4000000000u;
  D11Passes passes;
  passes.render = passes.compute = passes.blit = passes.clear = 4000000000ull;
  for (auto &c : passes.cut_applied)
    c = 4000000000ull;
  for (auto &c : passes.cut_would)
    c = 4000000000ull;
  passes.bytes_avoided = passes.bytes_avoidable = ~0ull >> 8;
  D11Period p;
  p.counts = counts.data();
  p.ticks = ticks.data();
  p.tick_hz = 24000000;
  p.presents = 1;
  p.elapsed_ns = 100000000; // 0.1 s: rates of 10 digits
  p.work = &work;
  p.passes = &passes;
  p.present_thread_ticks = ~0ull >> 8;
  p.level = 2;
  auto lines = FormatD11Report(p);
  CHECK_EQ(lines.size(), 1u + 4 + 8);
  for (auto &line : lines)
    CHECK(FormatLogLine("info:  ", line).size() <= kLogMessageMaxBytes);
  // fewer than 16 methods: as many as were called
  std::vector<uint32_t> few(kD11CallCount, 0);
  few[kD11IdImmediate + D11X_Map] = 3;
  few[kD11IdImmediate + D11X_Unmap] = 3;
  D11Period q;
  q.counts = few.data();
  q.presents = 1;
  q.elapsed_ns = kSecond;
  auto short_report = FormatD11Report(q);
  CHECK(short_report[1] == "d3d11 calls, top 1-2: Map 3/s (3.0/Present), Unmap 3/s (3.0/Present)");
  CHECK(Contains(short_report[0], "6.0 per Present (1 Presents/s)"));
}

/* Spec 05 item 92: a draw skipped for want of a vertex shader is counted, and logged once; the
   skipped draws by reason in the work line. */
void
TestSkippedDraws() {
  DrawSkips skips;
  CHECK(skips.note(DrawSkip::NoVertexShader)); // the first: the line
  CHECK(!skips.note(DrawSkip::NoVertexShader));
  CHECK(!skips.note(DrawSkip::PipelineFailed)); // other reasons never write it
  CHECK(!skips.note(DrawSkip::InvalidState));
  CHECK(!skips.note(DrawSkip::NoVertexShader));
  CHECK_EQ(skips.count(DrawSkip::NoVertexShader), 3u);
  CHECK_EQ(skips.count(DrawSkip::PipelineFailed), 1u);
  CHECK_EQ(skips.count(DrawSkip::InvalidState), 1u);
  CHECK(std::string(kNoVertexShaderLine) == "[d3d11] Draw: no vertex shader bound, draw skipped");
  CHECK(&ProcessDrawSkips() == &ProcessDrawSkips());

  // the work line: unchanged with none skipped, the reasons per Present with some
  std::vector<uint32_t> counts(kD11CallCount, 0);
  D11Work work;
  work.draws = 40;
  D11Period p;
  p.counts = counts.data();
  p.presents = 10;
  p.elapsed_ns = kSecond;
  p.work = &work;
  CHECK(FormatD11Report(p)[1] == "d3d11 work per Present: 4.0 draws (0.0 indirect), 0.0 dispatches, maps 0.0 discard "
                                 "/ 0.0 no-overwrite / 0.0 other, 0.0 updates, 0.0 copies, 0.0 clears, 0.0 command "
                                 "lists");
  work.draws_skipped[unsigned(DrawSkip::NoVertexShader)] = 25;
  work.draws_skipped[unsigned(DrawSkip::InvalidState)] = 5;
  CHECK(FormatD11Report(p)[1] == "d3d11 work per Present: 4.0 draws (0.0 indirect), 0.0 dispatches, maps 0.0 discard "
                                 "/ 0.0 no-overwrite / 0.0 other, 0.0 updates, 0.0 copies, 0.0 clears, 0.0 command "
                                 "lists; 3.0 draws skipped (2.5 no vertex shader, 0.0 pipeline failed, 0.5 invalid "
                                 "state)");
}

/* Spec 05 item 95: the work line per device: a device's calls and work, the devices in order,
   work with no device call running, devices 8 and after in one slot; the other lines use the sum. */
void
TestDeviceWork() {
  CHECK_EQ(D11WorkSlot(0), 0u);
  CHECK_EQ(D11WorkSlot(7), 7u);
  CHECK_EQ(D11WorkSlot(8), 8u);
  CHECK_EQ(D11WorkSlot(40), 8u);
  CHECK(D11WorkSlotName(0) == "no device");
  CHECK(D11WorkSlotName(2) == "device 2");
  CHECK(D11WorkSlotName(8) == "device 8+");

  D11CallTable table;
  table.startIfIdle(kSecond);
  for (int i = 0; i < 10; i++)
    table.countPresent();
  // device 1 presents: 40 draws; device 2 decodes: 1150 calls, 50 copies and 30 maps, no draw
  table.work(1).draws = 40;
  for (int i = 0; i < 1150; i++)
    table.countDevice(2);
  table.work(2).copies = 50;
  table.work(2).map_other = 30;
  table.work(2).discards[0][unsigned(DiscardOutcome::Pooled)] = 20;
  table.work(1).discards[0][unsigned(DiscardOutcome::Pooled)] = 10;
  table.work(0).clears = 10;   // no device call running
  table.work(12).updates = 20; // device 12: the last slot
  auto lines = table.takeReport(11 * kSecond, D11Passes{}, 1, 1);
  // summary, no top line (no call counted), four work lines, six more per-Present lines
  CHECK_EQ(lines.size(), 1u + 4 + 6);
  if (lines.size() != 11)
    return;
  CHECK(lines[1] == "d3d11 work per Present, no device (0 calls/s): 0.0 draws (0.0 indirect), 0.0 dispatches, maps "
                    "0.0 discard / 0.0 no-overwrite / 0.0 other, 0.0 updates, 0.0 copies, 1.0 clears, 0.0 command "
                    "lists");
  CHECK(lines[2] == "d3d11 work per Present, device 1 (0 calls/s): 4.0 draws (0.0 indirect), 0.0 dispatches, maps "
                    "0.0 discard / 0.0 no-overwrite / 0.0 other, 0.0 updates, 0.0 copies, 0.0 clears, 0.0 command "
                    "lists");
  CHECK(lines[3] == "d3d11 work per Present, device 2 (115 calls/s): 0.0 draws (0.0 indirect), 0.0 dispatches, maps "
                    "0.0 discard / 0.0 no-overwrite / 3.0 other, 0.0 updates, 5.0 copies, 0.0 clears, 0.0 command "
                    "lists");
  CHECK(lines[4] == "d3d11 work per Present, device 8+ (0 calls/s): 0.0 draws (0.0 indirect), 0.0 dispatches, maps "
                    "0.0 discard / 0.0 no-overwrite / 0.0 other, 2.0 updates, 0.0 copies, 0.0 clears, 0.0 command "
                    "lists");
  // the discards line is the sum of every device's
  CHECK(lines[5] == "d3d11 discards per Present: 0.0 next slice, 3.0 pooled, 0.0 new buffers (0.0 KB); deferred "
                    "0.0, 0.0, 0.0 (0.0 KB)");

  // a period with Presents and nothing counted: one line says so; every slot was reset
  for (int i = 0; i < 10; i++)
    table.countPresent();
  auto none = table.takeReport(21 * kSecond, D11Passes{}, 1, 1);
  CHECK(none.size() > 1 && none[1] == "d3d11 work per Present: none counted");
  CHECK_EQ(table.work(2).copies, 0u);

  // AddWork covers the arrays as well as the counters
  D11Work a, b;
  a.repeated[D11X_Draw] = 2;
  b.repeated[D11X_Draw] = 3;
  b.pass_starts[unsigned(PassStart::Copy)] = 4;
  b.child_inside[1] = 5;
  b.draws_skipped[unsigned(DrawSkip::InvalidState)] = 6;
  b.query_parked_ns = 7;
  b.discard_new_bytes[1] = 8;
  AddWork(a, b);
  CHECK_EQ(a.repeated[D11X_Draw], 5u);
  CHECK_EQ(a.pass_starts[unsigned(PassStart::Copy)], 4u);
  CHECK_EQ(a.child_inside[1], 5u);
  CHECK_EQ(a.draws_skipped[unsigned(DrawSkip::InvalidState)], 6u);
  CHECK_EQ(a.query_parked_ns, 7u);
  CHECK_EQ(a.discard_new_bytes[1], 8u);
  CHECK(HasWorkLine(b)); // a skipped draw is on the work line
  CHECK(!HasWorkLine(D11Work{}));
}

} // namespace

int
main() {
  TestSwitch();
  TestIds();
  TestReport();
  TestCutsAndTime();
  TestQueryAndChildLines();
  TestCap();
  TestSkippedDraws();
  TestDeviceWork();
  return TestSummary("test_d3d11_call_stats");
}
