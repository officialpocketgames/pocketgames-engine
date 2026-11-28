# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the MYIOSDECK author
#
# Spec 05, the build 109 regression: finds ARM64EC thunks with the struct-return body.
#
# x64 code calls an ARM64EC function through its entry thunk, which moves the x64 arguments to
# the ARM64 registers. clang names an entry thunk after the x64 signature
# ($ientry_thunk$cdecl$<return>$<parameters>) and emits one COMDAT per name; within an object
# the first function that needs a name decides its body, and the linker keeps one copy of each
# name for the whole DLL. A free function that returns a structure through a hidden pointer
# gets the struct-return body: it moves x0 (the x64 rcx, the hidden pointer) to x8 and shifts
# every other argument down by one. Usually the name says so ("m<size>" as the return), but
# clang 22.1.4 (llvm-mingw 20260421) names a free function returning an 8-byte class with a
# destructor or copy constructor (Com<T>, a WMT handle) as if it returned a 64-bit integer:
# "i8", the hidden pointer not counted. A plain function with the same parameters gets the same
# name and needs a body that passes its arguments through. When the struct-return copy is the
# one kept, x64 calls to every plain function of that signature see their arguments shifted
# (build 109: CreateD3D11Device's five parameters gave the name of every five-parameter COM
# method, and CreateVertexShader stored through a return address). tests/arm64ec/probe.cpp
# shows the naming. Exit thunks ($iexit_thunk$, ARM64EC code calling code that may be x64, such
# as a method of an object the program made) have the same problem the other way round.
#
# Member functions are affected too: mingw's C++ ABI (Itanium) passes the hidden pointer first,
# before `this` (build 109's tree: Texture::allocate, DynamicBuffer::allocateRing and others
# returning an Rc). A struct-return function whose name has a plain body is wrong only for x64
# calls to that one function; x64 code calls COM methods and exports, never these, so this
# script doesn't look for that.
#
# This script reads COFF objects (plain and /bigobj), lists every thunk symbol with the
# functions .hybmp$x maps to it, and classifies its body:
#   entry thunk: struct-return when `mov x8, xN` comes before the call to the function
#                (`blr x9`), plain when it doesn't, unknown when there is no `blr x9`;
#   exit thunk:  struct-return when `mov xN, x8` comes before the call to the dispatcher
#                (`blr x16`), plain when it doesn't, unknown when there is no `blr x16`.
# A name whose return is "m<size>" serves struct returns of that size only, so any body is left
# alone. Any other name fails when its body is struct-return or unknown: one FAIL line, with
# every function the name serves, and exit status 1. One exception, a NOTE line instead: an
# entry thunk name that serves only libc++ functions (std::, in every object scanned), such as
# the std::format internals upstream's HUD instantiates. x64 code never calls those, and no COM
# method or export shares the name, so no copy of it is ever used.
# Usage: arm64ec_thunks.py [--list] [--expect-failures] object... (@FILE: one object per line)
#   --list             also prints every thunk with its class and users;
#   --expect-failures  inverts the status (exit 0 only when there is a failure): the self-test
#                      on tests/arm64ec/probe.cpp, which must show the hazard.
# Sources: Microsoft PE format (COFF header, /bigobj header, section table, symbol table,
# COMDAT); Microsoft "Overview of ARM64EC ABI conventions" (entry and exit thunks, register
# mapping); ARM Architecture Reference Manual (ORR shifted register, BLR encodings).

import struct
import sys

BLR_X9 = 0xD63F0120
BLR_X16 = 0xD63F0200


def is_mov_to_x8(word):
    # ORR X8, XZR, Xm (no shift): 1 01 01010 00 0 Rm 000000 11111 01000
    return (word & 0xFFE0FFFF) == 0xAA0003E8


def is_mov_from_x8(word):
    # ORR Xd, XZR, X8
    return (word & 0xFFFFFFE0) == 0xAA0803E0


class CoffObject:
    def __init__(self, path):
        self.path = path
        data = open(path, "rb").read()
        self.data = data
        sig1, sig2 = struct.unpack_from("<HH", data, 0)
        if sig1 == 0 and sig2 == 0xFFFF:
            # ANON_OBJECT_HEADER_BIGOBJ: NumberOfSections at 44, PointerToSymbolTable at 48,
            # NumberOfSymbols at 52; sections start at 56; 20-byte symbols, 32-bit section numbers.
            self.nsections, self.symtab, self.nsyms = struct.unpack_from("<III", data, 44)
            sec_off, self.symsize, self.secnum_fmt = 56, 20, "<i"
        else:
            _, self.nsections, _, self.symtab, self.nsyms, opthdr, _ = struct.unpack_from("<HHIIIHH", data, 0)
            sec_off, self.symsize, self.secnum_fmt = 20 + opthdr, 18, "<h"
        self.strtab = self.symtab + self.nsyms * self.symsize
        self.sections = []
        for i in range(self.nsections):
            raw = data[sec_off + i * 40: sec_off + i * 40 + 40]
            name = raw[:8]
            if name.startswith(b"/"):
                name = self.cstr(self.strtab + int(name[1:].rstrip(b"\0")))
            else:
                name = name.rstrip(b"\0").decode("latin1")
            size, ptr = struct.unpack_from("<II", raw, 16)
            self.sections.append((name, size, ptr))
        self.symbols = {}  # index -> (name, value, section number, 1-based)
        i = 0
        while i < self.nsyms:
            raw = data[self.symtab + i * self.symsize: self.symtab + (i + 1) * self.symsize]
            if raw[:4] == b"\0\0\0\0":
                name = self.cstr(self.strtab + struct.unpack_from("<I", raw, 4)[0])
            else:
                name = raw[:8].rstrip(b"\0").decode("latin1")
            value = struct.unpack_from("<I", raw, 8)[0]
            secnum = struct.unpack_from(self.secnum_fmt, raw, 12)[0]
            self.symbols[i] = (name, value, secnum)
            i += 1 + raw[self.symsize - 1]

    def cstr(self, off):
        end = self.data.index(b"\0", off)
        return self.data[off:end].decode("latin1")

    def hybmp(self):
        """(function symbol name, thunk symbol name, kind) for every .hybmp$x entry."""
        out = []
        for name, size, ptr in self.sections:
            if name != ".hybmp$x":
                continue
            for k in range(size // 12):
                f, t, kind = struct.unpack_from("<III", self.data, ptr + k * 12)
                fn = self.symbols.get(f, ("?%d" % f, 0, 0))[0]
                tn = self.symbols.get(t, ("?%d" % t, 0, 0))[0]
                out.append((fn, tn, kind))
        return out

    def body(self, symbol_name):
        """The 32-bit words from a defined symbol to the end of its section, or None."""
        for name, value, secnum in self.symbols.values():
            if name != symbol_name or secnum <= 0:
                continue
            _, size, ptr = self.sections[secnum - 1]
            if ptr == 0 or value >= size:
                return None
            raw = self.data[ptr + value: ptr + size]
            return [struct.unpack_from("<I", raw, o)[0] for o in range(0, len(raw) - 3, 4)]
        return None


def classify(thunk, words):
    if words is None:
        return "undefined"
    entry = thunk.startswith("$ientry_thunk$")
    call = BLR_X9 if entry else BLR_X16
    test = is_mov_to_x8 if entry else is_mov_from_x8
    for w in words:
        if w == call:
            return "plain"
        if test(w):
            return "struct-return"
    return "unknown"


LIBCXX_PREFIXES = ("_ZNSt", "_ZNKSt", "_ZSt", "_ZNVSt", "_ZNVKSt")


def libcxx_only(users):
    """True when every function (its ARM64EC '#' mangling dropped) is in namespace std."""
    return bool(users) and all(fn.lstrip("#").startswith(LIBCXX_PREFIXES) for fn in users)


def struct_named(thunk):
    """True when the name's return part is m<size>: "$ientry_thunk$cdecl$m24$i8" and so on."""
    parts = thunk.split("$")
    # "", "ientry_thunk", "cdecl", "<return>", "<parameters>"
    return len(parts) > 3 and parts[3].startswith("m")


def main(argv):
    show = False
    expect = False
    paths = []
    for a in argv:
        if a == "--list":
            show = True
        elif a == "--expect-failures":
            expect = True
        elif a.startswith("@"):
            with open(a[1:]) as f:
                paths.extend(line.rstrip("\n") for line in f if line.strip())
        else:
            paths.append(a)
    if not paths:
        print("usage: arm64ec_thunks.py [--list] [--expect-failures] object...", file=sys.stderr)
        return 2

    # thunk name -> {"classes": {object: class}, "users": {object: [functions]}}
    thunks = {}
    for path in paths:
        obj = CoffObject(path)
        for fn, tn, kind in obj.hybmp():
            if not (tn.startswith("$ientry_thunk$") or tn.startswith("$iexit_thunk$")):
                continue
            t = thunks.setdefault(tn, {"classes": {}, "users": {}})
            t["users"].setdefault(path, []).append(fn)
            if path not in t["classes"]:
                t["classes"][path] = classify(tn, obj.body(tn))

    failures = 0
    notes = 0
    counts = {}
    for tn in sorted(thunks):
        t = thunks[tn]
        defined = {p: c for p, c in t["classes"].items() if c != "undefined"}
        for c in defined.values():
            counts[c] = counts.get(c, 0) + 1
        bad = {} if struct_named(tn) else {p: c for p, c in defined.items() if c != "plain"}
        if show:
            kinds = sorted(set(defined.values())) or ["undefined"]
            print("%s %s" % (tn, ",".join(kinds)))
            for p in sorted(t["users"]):
                for fn in t["users"][p]:
                    print("    %s: %s" % (p, fn))
        users = sorted(set(fn for fns in t["users"].values() for fn in fns))
        exempt = tn.startswith("$ientry_thunk$") and libcxx_only(users)
        for p, c in sorted(bad.items()):
            if exempt:
                notes += 1
                print("NOTE %s: %s has the %s body; the name serves only libc++ functions (%d): %s"
                      % (p, tn, c, len(users), " ".join(users)))
                continue
            failures += 1
            print("FAIL %s: %s has the %s body; the name serves %d function(s) in %d object(s): %s"
                  % (p, tn, c, len(users), len(t["users"]), " ".join(users)))
    print("arm64ec_thunks: %d object(s), %d thunk name(s); bodies: %s; %d note(s); %d failure(s)%s"
          % (len(paths), len(thunks),
             ", ".join("%s %d" % (k, counts[k]) for k in sorted(counts)) or "none", notes, failures,
             " (expected)" if expect else ""))
    if expect:
        return 0 if failures else 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
