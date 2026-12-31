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
            elif w[0] == "s" and len(w) >= 4:  # tid pc count [caller]
                samples.append((int(w[1]), int(w[2], 16), int(w[3]), int(w[4], 16) if len(w) > 4 else 0))
    mods.sort()
    starts = [m[0] for m in mods]

    def module_of(pc):
        i = bisect.bisect_right(starts, pc) - 1
        return mods[i] if i >= 0 and pc < mods[i][1] else None

    # addresses of each module as addr2line wants them
    per_file = collections.defaultdict(set)
    where = {}
    bases = {}
    for pc in {s[1] for s in samples} | {s[3] for s in samples if s[3]}:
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

    by_thread = collections.Counter()
    for tid, _, n, _ in samples:
        by_thread[tid] += n
    total = sum(by_thread.values())
    print(f"{system}: {total} samples (about 1 per ms of running time), {len(by_thread)} threads")
    for tid, n in by_thread.most_common(a.threads):
        fns = collections.Counter()
        for t, pc, c, caller in samples:
            if t != tid:
                continue
            name, loc = where[pc]
            fn = func.get(loc) if loc else None
            text = f"{name}: {fn}" if fn else name
            if caller:  # C library: what called it says more than which one
                cname, cloc = where[caller]
                cfn = func.get(cloc) if cloc else None
                text = f"{name} <- {cname}: {cfn}" if cfn else f"{name} <- {cname}"
            fns[text] += c
        print(f"\n== thread {tid} {names.get(tid, '')}: {n} samples ({n * 100 / total:.1f} %)")
        for f, c in fns.most_common(a.top):
            print(f"{c:8d} {c * 100 / n:5.1f} %  {f[:110]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
