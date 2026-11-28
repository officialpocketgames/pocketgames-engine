#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the MYIOSDECK author
#
# Spec 05, the build 109 regression: no ARM64EC thunk of DXMT's Windows half may have the
# struct-return body under a name that plain functions share (tests/arm64ec_thunks.py says
# why: clang names a free function returning an 8-byte class like one returning an integer,
# and the copy the linker keeps then shifts the arguments of every x64 call to a COM method
# of the same signature).
#
# Usage:
#   check-arm64ec-thunks.sh --objects DIR
#       scans every .o and .obj under DIR: a meson build of dxmt with build-win-arm64ec.txt,
#       with the real flags. The way to check a build before it ships.
#   check-arm64ec-thunks.sh --compile WORKDIR [dxmt tree]
#       compiles the sources of the arm64ec DLLs (d3d11 with d3d10, d3d10core, dxgi, d3d9,
#       winemetal, and the dxmt, util and DXBCParser libraries they link; the lists are read
#       from the tree's meson.build files, util's iOS branch) with -O2 into WORKDIR and scans
#       them. Generated headers are stand-ins: version.h, and dxmt_command.h with a one-byte
#       library (no thunk depends on its contents).
# Both first compile tests/arm64ec/probe.cpp and require the scan to find the hazard there,
# so a toolchain that stops showing it, or a scanner that stops seeing it, is noticed.
# The compiler is $LLVM_MINGW_DIR/bin/arm64ec-w64-mingw32-clang++ (and -clang), else from PATH.
# JOBS (default 4) compiles in parallel. POSIX sh; needs python3.

set -eu

here=$(cd "$(dirname "$0")" && pwd)

usage() {
    echo "usage: check-arm64ec-thunks.sh --objects DIR | --compile WORKDIR [dxmt tree]" >&2
    exit 2
}

[ $# -ge 2 ] || usage
mode=$1
dir=$2
tree=${3:-"$here/../dxmt"}
jobs=${JOBS:-4}

if [ -n "${LLVM_MINGW_DIR:-}" ]; then
    cxx="$LLVM_MINGW_DIR/bin/arm64ec-w64-mingw32-clang++"
    cc="$LLVM_MINGW_DIR/bin/arm64ec-w64-mingw32-clang"
else
    cxx=$(command -v arm64ec-w64-mingw32-clang++ || true)
    cc=$(command -v arm64ec-w64-mingw32-clang || true)
fi
[ -n "$cxx" ] && [ -x "$cxx" ] && [ -x "$cc" ] || {
    echo "check-arm64ec-thunks: no arm64ec-w64-mingw32-clang++ (set LLVM_MINGW_DIR)" >&2
    exit 1
}

case "$mode" in
    --objects) [ -d "$dir" ] || { echo "check-arm64ec-thunks: $dir is not a directory" >&2; exit 1; } ;;
    --compile) mkdir -p "$dir" ;;
    *) usage ;;
esac

# the self-test: the probe must show the hazard
probe_dir=$(mktemp -d "${TMPDIR:-/tmp}/arm64ec-probe.XXXXXX")
trap 'rm -rf "$probe_dir"' EXIT INT TERM
"$cxx" -std=c++20 -O2 -c "$here/arm64ec/probe.cpp" -o "$probe_dir/probe.o"
if ! python3 "$here/arm64ec_thunks.py" --expect-failures "$probe_dir/probe.o" > "$probe_dir/probe.txt"; then
    cat "$probe_dir/probe.txt"
    echo "check-arm64ec-thunks: FAIL the probe shows no struct-return body under a plain name;" \
        "the toolchain or the scanner changed (see tests/arm64ec/probe.cpp)"
    exit 1
fi
echo "check-arm64ec-thunks: probe: $(tail -n 1 "$probe_dir/probe.txt")"

if [ "$mode" = --compile ]; then
    src="$tree/src"
    for f in "$src/util/meson.build" "$src/dxmt/meson.build" "$src/dxgi/meson.build" \
        "$src/d3d11/meson.build" "$src/d3d10/meson.build" "$src/d3d9/meson.build" \
        "$src/winemetal/meson.build" "$tree/libs/DXBCParser/meson.build"; do
        [ -f "$f" ] || { echo "check-arm64ec-thunks: $f missing" >&2; exit 1; }
    done

    # list_sources <meson.build> <variable>...: the quoted .c/.cpp entries of those lists,
    # relative to the meson.build's directory. In `if dxmt_native` ... `elif dxmt_ios` ...
    # `else` ... `endif`, only the dxmt_ios branch counts (the Windows half on iOS).
    list_sources() {
        f=$1
        shift
        LC_ALL=C awk -v vars="$*" '
            BEGIN { n = split(vars, v, " "); for (i = 1; i <= n; i++) want[v[i]] = 1 }
            { line = $0; sub(/\r$/, "", line); sub(/#.*/, "", line) }
            line ~ /^[ \t]*if[ \t]+dxmt_native[ \t]*$/ { chain = 1; skip = 1; next }
            chain && line ~ /^[ \t]*elif[ \t]+dxmt_ios[ \t]*$/ { skip = 0; next }
            chain && line ~ /^[ \t]*else[ \t]*$/ { skip = 1; next }
            chain && line ~ /^[ \t]*endif[ \t]*$/ { chain = 0; skip = 0; next }
            match(line, /^[ \t]*[a-z0-9_]+[ \t]*\+?=/) {
                name = substr(line, RSTART, RLENGTH); gsub(/[ \t+=]/, "", name)
                collecting = (name in want)
            }
            collecting && !skip {
                rest = line
                while (match(rest, /\047[^\047]+\.(c|cpp)\047/)) {
                    print substr(rest, RSTART + 1, RLENGTH - 2)
                    rest = substr(rest, RSTART + RLENGTH)
                }
            }
            collecting && line ~ /\]/ { collecting = 0 }
        ' "$f" | while read -r s; do echo "$(dirname "$f")/$s"; done
    }

    list="$dir/sources.txt"
    : > "$list"
    list_sources "$src/util/meson.build" util_src >> "$list"
    list_sources "$src/dxmt/meson.build" dxmt_src >> "$list"
    list_sources "$src/dxgi/meson.build" dxgi_src >> "$list"
    list_sources "$src/d3d11/meson.build" d3d11_src d3d10_src >> "$list"
    list_sources "$src/d3d10/meson.build" d3d10core_src >> "$list"
    list_sources "$src/d3d9/meson.build" d3d9_src >> "$list"
    list_sources "$src/winemetal/meson.build" winemetal_src >> "$list"
    list_sources "$tree/libs/DXBCParser/meson.build" dxbc_parser_src >> "$list"
    count=$(wc -l < "$list")
    [ "$count" -ge 100 ] || {
        echo "check-arm64ec-thunks: only $count sources read from the meson.build files" >&2
        exit 1
    }
    while read -r s; do
        [ -f "$s" ] || { echo "check-arm64ec-thunks: $s (from meson.build) missing" >&2; exit 1; }
    done < "$list"

    gen="$dir/gen"
    mkdir -p "$gen" "$dir/obj"
    printf '#pragma once\n#define DXMT_VERSION "arm64ec-thunk-check"\n' > "$gen/version.h"
    printf 'unsigned char dxmt_command[] = { 0 };\nunsigned int dxmt_command_len = 1;\n' > "$gen/dxmt_command.h"

    defs="-DNOMINMAX -D_WIN32_WINNT=0xa00 -DDXMT_IOS=1 -DDXMT_PAGE_SIZE=4096"
    incs="-I$gen -I$tree/include -I$tree/libs -I$src/util -I$src/dxmt -I$src/dxgi -I$src/d3d11"
    incs="$incs -I$src/d3d10 -I$src/d3d9 -I$src/winemetal -I$src/airconv -I$tree/libs/DXBCParser"
    export cxx cc defs incs dir
    # one object per source, named after its path; compile errors go to <object>.log
    xargs -P "$jobs" -n 1 sh -c '
        s=$1
        o="$dir/obj/$(echo "$s" | sed "s|.*/src/||; s|.*/libs/||; s|[/.]|_|g").o"
        case "$s" in
            *.c) "$cc" -O2 -fblocks -w $defs $incs -c "$s" -o "$o" 2> "$o.log" ;;
            *) "$cxx" -std=c++20 -O2 -fblocks -w $defs $incs -c "$s" -o "$o" 2> "$o.log" ;;
        esac || { echo "check-arm64ec-thunks: FAIL compiling $s:"; head -n 20 "$o.log"; exit 255; }
    ' sh < "$list" || { echo "check-arm64ec-thunks: FAIL a source did not compile"; exit 1; }
    objects="$dir/obj"
    echo "check-arm64ec-thunks: compiled $count sources"
else
    objects=$dir
fi

find "$objects" -type f \( -name '*.o' -o -name '*.obj' \) | LC_ALL=C sort > "$probe_dir/objects.txt"
[ -s "$probe_dir/objects.txt" ] || { echo "check-arm64ec-thunks: no objects under $objects" >&2; exit 1; }
# all objects in one scan (a name's copies are compared across them), the list from a file
python3 "$here/arm64ec_thunks.py" "@$probe_dir/objects.txt"
