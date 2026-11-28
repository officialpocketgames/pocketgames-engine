// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 90 (round 20): the [dxmt-mem] lines (dxmt_mem_report.cpp).
#pragma once

namespace dxmt::memledger {

/* Spec 07 clarification 10: each command queue holds the report thread from its creation to its
   destruction. The first hold starts it: it wakes every 250 ms and writes the lines
   ReportSchedule says are due. The last drop stops it and waits for it to end before returning,
   so no code of the module runs on it after the last device goes. DXMT_MEM_LOG=0 leaves the
   lines out (the ledger still counts). Not in the ios_wow_native build, whose threads may not
   outlive a program (spec 33). */
void HoldReport();
void DropReport();

} // namespace dxmt::memledger
