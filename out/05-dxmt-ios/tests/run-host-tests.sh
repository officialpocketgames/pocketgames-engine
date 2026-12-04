#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the MYIOSDECK author
#
# Spec 05 Part I, spec 06 Part F and spec 07 Part D: builds and runs the host unit tests (BC
# decoder, mip-clamp policy, 32-bit pointer/chain/record helpers, atomic wait,
# the DXSO 32-bit argument chain, the Direct3D 9 iOS rules, the Direct3D 9 call
# statistics and their call-site coverage; spec 05 clarification 10: the fixes adopted
# from steamac's DXMT patches; clarification 12: the shader cache's log lines; clarification
# 13: the six upstream DXMT shader fixes; spec 33: the ios_wow_native build's platform layer,
# and the whole native build compiled, link-checked and its seam called on Linux) with any
# C++20 compiler.
# Usage: run-host-tests.sh [build-dir]
# CXX selects the C++ compiler (default c++), CC the C compiler (default cc).

set -eu

here=$(cd "$(dirname "$0")" && pwd)
src="$here/../dxmt/src"
build=${1:-"$here/build"}
cxx=${CXX:-c++}
cc=${CC:-cc}
flags="-std=c++20 -O1 -Wall -Wextra -Werror"
native="$src/../include/native"

mkdir -p "$build"

$cxx $flags -I"$src/dxmt" -o "$build/test_bc_decode" "$here/test_bc_decode.cpp" "$src/dxmt/dxmt_bc_decode.cpp"
$cxx $flags -I"$src/dxmt" -o "$build/test_mip_clamp" "$here/test_mip_clamp.cpp"
$cxx $flags -I"$src/winemetal" -I"$src/winemetal/unix" -o "$build/test_wow64" "$here/test_wow64.cpp"
$cxx $flags -pthread -I"$src/util" -o "$build/test_atomic_wait" "$here/test_atomic_wait.cpp"
$cxx $flags -I"$src/airconv" -I"$src/winemetal/unix" -o "$build/test_dxso_args32" "$here/test_dxso_args32.cpp"
$cxx $flags -I"$src/d3d9" -o "$build/test_d3d9_policy" "$here/test_d3d9_policy.cpp"
# Spec 07 clarification 5: the failed-call lines.
$cxx $flags -I"$src/d3d9" -o "$build/test_d3d9_fail_log" "$here/test_d3d9_fail_log.cpp"
# Spec 07 clarification 8: the Direct3D 9 adapter identity and PG_D3D9_ADAPTER.
$cxx $flags -I"$src/d3d9" -o "$build/test_d3d9_adapter" "$here/test_d3d9_adapter.cpp"
# Spec 07 clarification 3: the call-statistics table and report, and the lists checked
# against d3d9.h's vtables (C, so d3d9.h declares each vtable as a struct).
$cxx $flags -I"$src/d3d9" -o "$build/test_d3d9_call_stats" "$here/test_d3d9_call_stats.cpp"
$cxx $flags -I"$src/util/log" -o "$build/test_log_cap" "$here/test_log_cap.cpp"
$cc -std=c11 -O1 -Wall -Wextra -Werror -I"$native/windows" -I"$native/directx" -I"$src/d3d9" \
  -o "$build/test_d3d9_call_list" "$here/test_d3d9_call_list.c"
$cxx $flags -I"$src/d3d11" -o "$build/test_swap_effect" "$here/test_swap_effect.cpp"
# Spec 05 round 19 (item 88): the swap-chain and DXGI-device methods that used to abort.
$cxx $flags -I"$src/d3d11" -o "$build/test_swapchain_state" "$here/test_swapchain_state.cpp"
# Dynamic-buffer discard: DXMT's own buffer code against fake Metal (bench_dynamic_discard.cpp).
# Optimised like the shipping build; run it by hand without --check for the 33k-cycle benchmark.
$cxx -std=c++20 -O2 -Wall -Wextra -Werror -DDXMT_PAGE_SIZE=4096 -DDXMT_NATIVE=1 -DDXMT_IOS=1 -D__cdecl= \
  -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" -I"$src/../include" \
  -I"$src/../include/native/windows" -I"$src/../include/native/directx" \
  -o "$build/bench_dynamic_discard" "$here/bench_dynamic_discard.cpp" \
  "$src/dxmt/dxmt_dynamic.cpp" "$src/dxmt/dxmt_buffer.cpp" "$src/dxmt/dxmt_allocation.cpp" "$src/util/util_bloom.cpp" \
  "$src/util/util_guest_memory.cpp" "$src/dxmt/dxmt_mem_ledger.cpp"
# Spec 06 round 2: the guest-memory ledger, its lines and the per-resource cap's rule.
$cxx $flags -I"$src/util" -I"$src/dxmt" -o "$build/test_guest_memory" "$here/test_guest_memory.cpp"
# Spec 05 clarification 10 (steamac's DXMT patches): 0019's slot reservation, 0017's integer
# render-target table, 0010/0011/0012's regression tests (with 0008's out-error slot), and
# 0002/0004/0023 against DXMT's own code with fake Metal.
# (DXMT's native Win32 shims, util_win32_compat.h and log.hpp, need __cdecl and have unused
# parameters; that is upstream's header, not the code under test.)
native_flags="-DDXMT_PAGE_SIZE=4096 -DDXMT_NATIVE=1 -DDXMT_IOS=1 -D__cdecl= -Wno-unused-parameter \
  -I$src/../include -I$src/../include/native/windows -I$src/../include/native/directx"
$cxx $flags -pthread -I"$src/dxmt" -I"$src/util" -o "$build/test_chunk_slots" "$here/test_chunk_slots.cpp"
$cxx $flags -DDXMT_NATIVE=1 -I"$src/airconv" -I"$src/winemetal" -o "$build/test_integer_rt_formats" \
  "$here/test_integer_rt_formats.cpp"
$cxx $flags -pthread $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" \
  -o "$build/test_scheduler_lifetime" "$here/test_scheduler_lifetime.cpp"
# Spec 07 clarification 10: a device's threads end before its DLLs go.
$cxx $flags -pthread $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" \
  -o "$build/test_thread_end" "$here/test_thread_end.cpp"
$cxx $flags $native_flags -I"$src/winemetal" -o "$build/test_metal_reference" "$here/test_metal_reference.cpp"
$cxx $flags -I"$src/d3d11" -I"$src/airconv" -o "$build/test_shader_bitcode" "$here/test_shader_bitcode.cpp"
$cxx $flags -pthread $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_core_fixes" "$here/test_core_fixes.cpp" "$src/dxmt/dxmt_allocation.cpp" \
  "$src/util/util_guest_memory.cpp" "$src/dxmt/dxmt_mem_ledger.cpp"
# Spec 06 round 3 (item 3): shader bytecode checked before use, each create and each refusal.
$cxx $flags -I"$src/d3d11" -o "$build/test_bytecode_check" "$here/test_bytecode_check.cpp"
# Spec 05 item 90: the Metal memory ledger on its own, and fed by DXMT's own allocation, buffer,
# texture and ring code against fake Metal.
$cxx $flags -pthread -I"$src/dxmt" -o "$build/test_mem_ledger" "$here/test_mem_ledger.cpp" \
  "$src/dxmt/dxmt_mem_ledger.cpp"
$cxx $flags -pthread $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_mem_track" "$here/test_mem_track.cpp" "$src/dxmt/dxmt_buffer.cpp" "$src/dxmt/dxmt_texture.cpp" \
  "$src/dxmt/dxmt_allocation.cpp" "$src/dxmt/dxmt_mem_ledger.cpp" "$src/dxmt/dxmt_bc_emulation.cpp" \
  "$src/dxmt/dxmt_bc_decode.cpp" "$src/util/util_guest_memory.cpp" "$src/util/util_bloom.cpp"
# Spec 05 item 91: the app's share table in C, as winemetal_unix.c uses it; DXMT's texture code
# sharing and opening through it against fake Metal, the share names, the lines and their 10 s
# counts, and the keyed mutex; check-no-mach-port-selectors.sh on objects made here.
$cc -std=c11 -O1 -Wall -Wextra -Werror -I"$src/winemetal/unix" -o "$build/test_share_table" \
  "$here/test_share_table.c"
$cxx $flags -pthread $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/winemetal/unix" \
  -I"$src/airconv" -I"$src/d3d11" -I"$src/dxgi" \
  -o "$build/test_share" "$here/test_share.cpp" "$src/d3d11/d3d11_share.cpp" "$src/dxmt/dxmt_texture.cpp" \
  "$src/dxmt/dxmt_allocation.cpp" "$src/dxmt/dxmt_mem_ledger.cpp" "$src/dxmt/dxmt_bc_emulation.cpp" \
  "$src/dxmt/dxmt_bc_decode.cpp" "$src/util/util_guest_memory.cpp" "$src/util/util_bloom.cpp" \
  "$src/d3d11/d3d11_device_log.cpp"
# Spec 05 clarification 12: when the shader cache's lookups are logged, and what a cache
# database holds (on small SQLite databases; the system's libsqlite3 with the declarations in
# tests/sqlite3-api, so no SQLite development package is needed; skipped without the library).
$cxx $flags -I"$src/dxmt" -o "$build/test_shader_cache_log" "$here/test_shader_cache_log.cpp"
# Spec 05 clarification 13 (six upstream DXMT fixes): the cache version and the conversion
# flag; check-shader-fixes.sh checks the converter's source (the converter needs LLVM 15).
$cxx $flags $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_shader_fixes" "$here/test_shader_fixes.cpp"
# Spec 05 clarification 17: FORMAT_SUPPORT2's typed UAV bits over the Apple7 table
# (dxmt_format.cpp with a fake device) and the read-write UAV log line.
$cxx $flags $native_flags -I"$src/dxmt" -I"$src/d3d11" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_format_support2" "$here/test_format_support2.cpp" "$src/dxmt/dxmt_format.cpp"
# Spec 05 clarifications 19 and 21: the constant-buffer bind rule, the frame trace's formats
# and cap (clarification 20's layouts are in test_wow64).
$cxx $flags -I"$src/d3d11" -o "$build/test_constant_buffer_bind" "$here/test_constant_buffer_bind.cpp"
$cxx $flags $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_frame_trace" "$here/test_frame_trace.cpp"
# Spec 05 clarification 23: Metal.hpp's compute-pipeline wrappers set every field (fake
# MTLDevice_newComputePipelineState over a dirty stack), and the unix side's threads guard.
$cxx $flags $native_flags -I"$src/winemetal" -I"$src/winemetal/unix" \
  -o "$build/test_compute_pipeline_info" "$here/test_compute_pipeline_info.cpp"
# Spec 05 clarification 25: the memory barrier before an indirect dispatch.
$cxx $flags -I"$src/winemetal" -I"$src/dxmt" -o "$build/test_indirect_dispatch" "$here/test_indirect_dispatch.cpp"
# Spec 05 clarification 28: the frame dump's switch, formats, names and limits.
$cxx $flags $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_frame_dump" "$here/test_frame_dump.cpp"
# Spec 05 clarification 54: commits held while the app isn't active (C and C++).
$cc -std=c11 -O1 -Wall -Wextra -Werror -pthread -I"$src/winemetal/unix" \
  -o "$build/test_app_active" "$here/test_app_active.c"
$cxx $flags -Wno-unused-function -pthread -x c++ -fsyntax-only "$src/winemetal/unix/app_active.h"
# Spec 05 item 89: the per-process ledger, released when a program's process ends (C and C++).
$cc -std=gnu11 -O1 -Wall -Wextra -Werror -pthread -I"$src/winemetal/unix" \
  -o "$build/test_proc_objects" "$here/test_proc_objects.c"
$cxx $flags -Wno-unused-function -pthread -x c++ -fsyntax-only "$src/winemetal/unix/winemetal_proc_objects.h"
# Spec 05 clarification 57: PG_DXMT_SERIALIZE's levels, the optimiser's loop, the waits.
$cxx $flags -I"$src/dxmt" -o "$build/test_serialize" "$here/test_serialize.cpp"
# Spec 05 clarification 63: the Direct3D 11 call statistics' report, the lists against the
# headers' vtables (C, so the headers declare each vtable as a struct); round 17's cuts.
$cxx $flags -I"$src/d3d11" -I"$src/util" -o "$build/test_d3d11_call_stats" "$here/test_d3d11_call_stats.cpp"
# Spec 05, the build 109 regression: the fault report's lines.
$cxx $flags -I"$src/d3d11" -o "$build/test_fault_log" "$here/test_fault_log.cpp"
# Spec 05 item 96: the display-settings call lines, their limit, nesting and DXMT's own calls.
$cxx $flags -pthread $native_flags -I"$src/dxgi" -I"$src/d3d11" -I"$src/util" -o "$build/test_display_log" \
  "$here/test_display_log.cpp"
# Spec 05 item 99: where a size comes from: the desktop, mode-list, swap chain, large-target and
# layer-read lines, the largest swap chain, once per size, the calling module.
$cxx $flags -pthread $native_flags -I"$src/dxgi" -I"$src/d3d11" -I"$src/dxmt" -I"$src/util" \
  -o "$build/test_display_size_log" "$here/test_display_size_log.cpp"
# Spec 05 item 95: the device numbers, the miss, handle and feature lines, the once-per-kind limits.
$cxx $flags -pthread $native_flags -I"$src/d3d11" -I"$src/util" -o "$build/test_d3d11_device_log" \
  "$here/test_d3d11_device_log.cpp"
$cc -std=c11 -O1 -Wall -Wextra -Werror -I"$native/windows" -I"$native/directx" -I"$src/d3d11" \
  -o "$build/test_d3d11_call_list" "$here/test_d3d11_call_list.c"
$cxx $flags $native_flags -I"$src/d3d11" -I"$src/dxmt" -o "$build/test_d3d11_cuts" "$here/test_d3d11_cuts.cpp"
# Spec 07 clarification 6: every Direct3D 9 vertex element type's decode, the stream rules, the
# declaration line.
$cxx $flags $native_flags -I"$src/d3d9" -I"$src/airconv" -o "$build/test_d3d9_vertex_input" \
  "$here/test_d3d9_vertex_input.cpp"
# Spec 07 clarification 9: UBYTE4N and D3DCOLOR elements at TEXCOORD6/7 through the DXSO decoder's
# dcls, and the Direct3D 9 draw's frame-trace lines.
$cxx $flags $native_flags -I"$src/d3d9" -I"$src/airconv" -o "$build/test_d3d9_frame_trace" \
  "$here/test_d3d9_frame_trace.cpp"
# Spec 07 clarification 11: the capability answers, the first caps, the shaders created.
$cxx $flags $native_flags -I"$src/d3d9" -o "$build/test_d3d9_caps_log" "$here/test_d3d9_caps_log.cpp"
# Spec 07 clarification 16: L6V5U5 and X8L8V8U8 converted to RGBA16Snorm, every texel.
$cxx $flags $native_flags -I"$src/d3d9" -o "$build/test_d3d9_bump_luminance" "$here/test_d3d9_bump_luminance.cpp"
# Spec 05 round 18: a polled Direct3D 11 query parks (items 80-83).
$cxx $flags -pthread -I"$src/dxmt" -I"$src/util" -I"$src/d3d11" -o "$build/test_d3d11_query_park" \
  "$here/test_d3d11_query_park.cpp"
# Spec 05 round 17, the encoder's side of the cuts (68, 70-72) and the trace's lines (64).
$cxx $flags $native_flags -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_pass_cuts" "$here/test_pass_cuts.cpp"
# Spec 05 clarification 30: the frame trace's state lines.
$cxx $flags $native_flags -I"$src/d3d11" -I"$src/dxmt" -I"$src/util" -I"$src/winemetal" -I"$src/airconv" \
  -o "$build/test_trace_state" "$here/test_trace_state.cpp"
# Spec 33 J5: the ios_wow_native build's platform layer (threads, QoS, thread ids, the device
# lock, the address wait, Part C's routing, the B4 wrappers, the ComObject hooks and the focus
# actions), with Part C's allocator and fakes of Wine's calls.
iwn="$here/ios-wow-native"
alloc33="$here/../../33-d3d9-native-wow64/alloc"
iwn_flags="-DDXMT_NATIVE=1 -DDXMT_IOS=1 -DDXMT_IOS_WOW_NATIVE=1 -DDXMT_PAGE_SIZE=4096 -D__cdecl= -Wno-unused-parameter \
  -I$src/../include -I$src/../include/native/windows -I$src/../include/native/directx -I$src/util -I$src/d3d9 \
  -I$alloc33 -include $src/util/util_ios_wow_native.h -include $iwn/linux-standins.h"
$cc -std=c11 -O1 -Wall -Wextra -Werror -pthread -c -o "$build/ios_wow_window_alloc.o" "$alloc33/ios_wow_window_alloc.c"
$cxx $flags -pthread $iwn_flags -o "$build/test_ios_wow_native_platform" "$iwn/test_ios_wow_native_platform.cpp" \
  "$src/util/util_ios_wow_native.cpp" "$src/util/log/log.cpp" "$src/util/util_env.cpp" "$src/util/util_string.cpp" \
  "$src/util/util_atomic_wait.cpp" "$build/ios_wow_window_alloc.o"
sqlite_lib=
for candidate in -lsqlite3 -l:libsqlite3.so.0; do
  if echo 'int main(void) { return 0; }' | $cc -x c - -o "$build/sqlite_probe" $candidate 2>/dev/null; then
    sqlite_lib=$candidate
    break
  fi
done
if [ -n "$sqlite_lib" ]; then
  $cc -std=c11 -O1 -Wall -Wextra -Werror -I"$here/sqlite3-api" -I"$src/winemetal/unix" \
    -o "$build/test_cache_contents" "$here/test_cache_contents.c" $sqlite_lib
fi

status=0
"$build/test_bc_decode" || status=1
"$build/test_mip_clamp" || status=1
"$build/test_wow64" || status=1
"$build/test_atomic_wait" || status=1
"$build/test_dxso_args32" || status=1
"$build/test_d3d9_policy" || status=1
"$build/test_d3d9_fail_log" || status=1
"$build/test_d3d9_adapter" || status=1
"$build/test_d3d9_vertex_input" || status=1
"$build/test_d3d9_frame_trace" || status=1
"$build/test_d3d9_caps_log" || status=1
"$build/test_d3d9_bump_luminance" || status=1
"$build/test_d3d9_call_stats" || status=1
"$build/test_log_cap" || status=1
"$build/test_d3d9_call_list" || status=1
sh "$here/check-d3d9-call-sites.sh" "$src/d3d9" || status=1
"$build/test_swap_effect" || status=1
"$build/test_swapchain_state" || status=1
"$build/bench_dynamic_discard" --check || status=1
"$build/test_guest_memory" || status=1
"$build/test_chunk_slots" || status=1
"$build/test_integer_rt_formats" || status=1
"$build/test_scheduler_lifetime" || status=1
"$build/test_thread_end" || status=1
"$build/test_metal_reference" || status=1
"$build/test_shader_bitcode" || status=1
"$build/test_core_fixes" || status=1
"$build/test_bytecode_check" || status=1
"$build/test_mem_ledger" || status=1
"$build/test_mem_track" || status=1
"$build/test_share_table" || status=1
"$build/test_share" || status=1
sh "$here/check-no-mach-port-selectors.sh" --self-test "$build" || status=1
sh "$here/check-ios-sources-mach-ports.sh" "$src/winemetal/unix" || status=1
"$build/test_shader_cache_log" || status=1
"$build/test_shader_fixes" || status=1
"$build/test_format_support2" || status=1
"$build/test_constant_buffer_bind" || status=1
"$build/test_frame_trace" || status=1
"$build/test_compute_pipeline_info" || status=1
"$build/test_indirect_dispatch" || status=1
"$build/test_frame_dump" || status=1
"$build/test_trace_state" || status=1
"$build/test_app_active" || status=1
"$build/test_proc_objects" || status=1
"$build/test_serialize" || status=1
"$build/test_d3d11_call_stats" || status=1
"$build/test_d3d11_device_log" || status=1
"$build/test_display_log" || status=1
"$build/test_display_size_log" || status=1
"$build/test_fault_log" || status=1
"$build/test_d3d11_call_list" || status=1
sh "$here/check-d3d11-call-sites.sh" "$src/d3d11" || status=1
"$build/test_d3d11_cuts" || status=1
"$build/test_d3d11_query_park" || status=1
"$build/test_pass_cuts" || status=1
sh "$here/check-shader-fixes.sh" "$src" || status=1
if [ -n "$sqlite_lib" ]; then
  "$build/test_cache_contents" "$build" || status=1
else
  echo "test_cache_contents: skipped (no libsqlite3 on this host)"
fi
"$build/test_ios_wow_native_platform" || status=1
# Spec 33 J4: Part C's allocator, which the native library holds (its own runner, in
# out/33-d3d9-native-wow64/alloc/tests, so this part's CI run covers it too)
CC="$cc" sh "$alloc33/tests/run-host-tests.sh" "$build/alloc33" || status=1
# Spec 33 B: the whole ios_wow_native build compiled on Linux, linked against fakes of what the
# app provides, and its seam called by a fake dispatch (needs Wine 11.4's include/ for the B4
# queries: WINE_SRC, as CI sets it, or the repository's refs/wine-11.4).
wine_tree=${WINE_SRC:-"$here/../../../refs/wine-11.4"}
if [ -f "$wine_tree/include/ntuser.h" ]; then
  WINE_SRC="$wine_tree" CC="$cc" CXX="$cxx" sh "$iwn/compile-native-linux.sh" "$build/ios-wow-native" || status=1
else
  echo "ios-wow-native/compile-native-linux.sh: skipped (no Wine 11.4 tree; set WINE_SRC)"
fi
exit $status
