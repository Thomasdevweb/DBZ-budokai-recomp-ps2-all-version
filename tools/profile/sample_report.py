#!/usr/bin/env python3
"""Report of a sampling profile written by the runner (DEC-124).

Usage:
  sample_report.py SAMPLES [--bin NAME=PATH ...] [--addr2line CMD] [--threads N] [--top N]

SAMPLES is the file of PS2_RUNNER_SAMPLE. Addresses are turned into
function names with addr2line, from the binaries as the run had them, or
from local copies given with --bin (ps2-game.exe=/path/to/ps2-game.exe; for a
Windows file use a MinGW addr2line: --addr2line x86_64-w64-mingw32-addr2line).
Prints the busiest threads and, for each, its busiest functions.

FR : rapport d'un profil par echantillons : fils les plus occupes et, pour
chacun, ses fonctions les plus couteuses.
"""
import argparse
import bisect
import collections
import ntpath
import os
import posixpath
import struct
import subprocess
import sys


def basename(path):
    return ntpath.basename(path) if "\\" in path else posixpath.basename(path)


def pe_image_base(path):
    """ImageBase of a PE file (addr2line expects ImageBase + RVA)."""
    with open(path, "rb") as f:
        head = f.read(4096)
    pe = struct.unpack_from("<I", head, 0x3C)[0]
    magic = struct.unpack_from("<H", head, pe + 24)[0]
    return struct.unpack_from("<Q", head, pe + 24 + 24)[0] if magic == 0x20B else struct.unpack_from("<I", head, pe + 24 + 28)[0]


def pe_exports(path):
    """Sorted (rva, name) of a PE file's exported functions: names for the
    system DLLs (ntdll, win32u...), which have no debug information. The
    nearest export below an address is only a hint for code that is not
    exported itself."""
    with open(path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    dirs = opt + (112 if magic == 0x20B else 96)
    exp_rva = struct.unpack_from("<I", data, dirs)[0]
    sections = []
    sec = opt + struct.unpack_from("<H", data, pe + 20)[0]
    for i in range(nsec):
        vsize, va, rsize, raw = struct.unpack_from("<IIII", data, sec + 40 * i + 8)
        sections.append((va, max(vsize, rsize), raw))

    def off(rva):
        for va, size, raw in sections:
            if va <= rva < va + size:
                return raw + rva - va
        raise ValueError(rva)

    if not exp_rva:
        return []
    e = off(exp_rva)
    nfun, nnames, afun, aname, aord = struct.unpack_from("<IIIII", data, e + 20)
    funcs = [struct.unpack_from("<I", data, off(afun) + 4 * i)[0] for i in range(nfun)]
    out = []
    for i in range(nnames):
        n = off(struct.unpack_from("<I", data, off(aname) + 4 * i)[0])
        ordinal = struct.unpack_from("<H", data, off(aord) + 2 * i)[0]
        out.append((funcs[ordinal], data[n:data.index(b"\0", n)].decode("ascii", "replace")))
    out.sort()
    return out


def elf_is_exec(path):
    with open(path, "rb") as f:
        head = f.read(18)
    return head[:4] == b"\x7fELF" and struct.unpack_from("<H", head, 16)[0] == 2  # ET_EXEC


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("samples")
    ap.add_argument("--bin", action="append", default=[], help="NAME=PATH: local copy of a module")
    ap.add_argument("--addr2line", default="addr2line")
    ap.add_argument("--threads", type=int, default=4)
    ap.add_argument("--top", type=int, default=20)
    a = ap.parse_args()
    local = dict(b.split("=", 1) for b in a.bin)

    system, mods, names, samples = "linux", [], {}, []
    with open(a.samples, errors="replace") as f:
        for line in f:
            w = line.split()
            if not w:
                continue
            if w[0] == "ps2-sampler":
                system = w[2]
            elif w[0] == "map" and len(w) >= 7:  # lo-hi perms offset dev inode path
                lo, hi = (int(x, 16) for x in w[1].split("-"))
                mods.append((lo, hi, int(w[3], 16), " ".join(w[6:])))
            elif w[0] == "module" and len(w) >= 4:
                lo = int(w[1], 16)
                mods.append((lo, lo + int(w[2], 16), 0, " ".join(w[3:])))
            elif w[0] == "thread":
                names[int(w[1])] = " ".join(w[2:])
            elif w[0] == "s" and len(w) == 4:
                samples.append((int(w[1]), int(w[2], 16), int(w[3])))
    mods.sort()
    starts = [m[0] for m in mods]

    def module_of(pc):
        i = bisect.bisect_right(starts, pc) - 1
        return mods[i] if i >= 0 and pc < mods[i][1] else None

    # addresses of each module as addr2line wants them
    per_file = collections.defaultdict(set)
    where = {}
    bases = {}
    for _, pc, _ in samples:
        m = module_of(pc)
        if not m:
            where[pc] = ("?", None)
            continue
        name = basename(m[3])
        path = local.get(name, m[3])
        if not os.path.exists(path):
            where[pc] = (name, None)
            continue
        if path not in bases:
            try:
                bases[path] = ("pe", pe_image_base(path)) if system == "windows" else ("exec" if elf_is_exec(path) else "dyn", 0)
            except (OSError, struct.error):
                bases[path] = None
        kind = bases[path]
        if not kind:
            where[pc] = (name, None)
            continue
        addr = kind[1] + (pc - m[0]) if kind[0] == "pe" else pc if kind[0] == "exec" else pc - m[0] + m[2]
        where[pc] = (name, (path, addr))
        per_file[path].add(addr)
    func = {}
    for path, addrs in per_file.items():
        addrs = sorted(addrs)
        for k in range(0, len(addrs), 2000):
            chunk = addrs[k:k + 2000]
            try:
                out = subprocess.run([a.addr2line, "-f", "-C", "-e", path] + [hex(x) for x in chunk], capture_output=True, text=True).stdout.split("\n")
            except OSError:
                out = []
            for i, x in enumerate(chunk):
                fn = out[2 * i] if 2 * i < len(out) else "??"
                func[(path, x)] = fn if fn and fn != "??" else None
        # PE files without DWARF (Release builds): the symbol table of nm, the
        # one next to addr2line; else (system DLLs) the nearest export (~)
        if bases[path][0] == "pe" and not any(func[(path, x)] for x in addrs):
            table = []
            nm = os.path.join(os.path.dirname(a.addr2line), os.path.basename(a.addr2line).replace("addr2line", "nm"))
            try:
                out = subprocess.run([nm, "-n", "-C", path], capture_output=True, text=True).stdout
                for line in out.splitlines():
                    w = line.split(None, 2)
                    if len(w) == 3 and w[1] in "tT" and not w[2].startswith("."):
                        table.append((int(w[0], 16) - bases[path][1], w[2]))
            except (OSError, ValueError):
                table = []
            mark = ""
            if not table:
                try:
                    table = pe_exports(path)
                except (OSError, ValueError, struct.error):
                    table = []
                mark = "~"
            rvas = [r for r, _ in table]
            for x in addrs:
                i = bisect.bisect_right(rvas, x - bases[path][1]) - 1
                if i >= 0:
                    func[(path, x)] = mark + table[i][1]

    by_thread = collections.Counter()
    for tid, _, n in samples:
        by_thread[tid] += n
    total = sum(by_thread.values())
    print(f"{system}: {total} samples (about 1 per ms of running time), {len(by_thread)} threads")
    for tid, n in by_thread.most_common(a.threads):
        fns = collections.Counter()
        for t, pc, c in samples:
            if t != tid:
                continue
            name, loc = where[pc]
            fn = func.get(loc) if loc else None
            fns[f"{name}: {fn}" if fn else name] += c
        print(f"\n== thread {tid} {names.get(tid, '')}: {n} samples ({n * 100 / total:.1f} %)")
        for f, c in fns.most_common(a.top):
            print(f"{c:8d} {c * 100 / n:5.1f} %  {f[:110]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
