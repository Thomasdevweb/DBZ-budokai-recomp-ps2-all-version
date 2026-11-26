#!/usr/bin/env python3
"""Milestone 5.4 on the real game (SLPS-25174): VU1 microprograms.

Usage: run_vu_game.py <ps2-vurecomp> <c-compiler> <source-dir>

1. ps2-vurecomp finds the microprogram images in the executable of the ISO
   named by PS2_TEST_ISO_SLPS25174 and recompiles them; the census must
   match the frozen baseline below and no instruction may be rejected.
2. Round trip: the listing of every image, assembled again by
   tools/vuasm/vuasm.py, must give the original bytes (decoder, text form
   and assembler agree on 51 357 game instructions).
3. The generated C compiles and links with the runtime; each image is
   selected by its bytes and runs from address 0 (smoke run, no result
   check: there is no oracle for the game's microcode, DEC-006).
Exit 77 (skipped) without the ISO. Generated files are derived from the
game and stay in a temporary directory removed afterwards.
"""
import json
import os
import re
import struct
import subprocess
import sys
import tempfile

# Frozen census (review before changing): images, instructions, D-bit pairs.
BASELINE = {"images": 92, "instructions": 51357, "rejected_instructions": 0, "[d bit]": 6}


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    vurecomp, cc, src = sys.argv[1:]
    iso = os.environ.get("PS2_TEST_ISO_SLPS25174")
    if not iso:
        print("SKIP: PS2_TEST_ISO_SLPS25174 not set")
        return 77
    sys.path.insert(0, os.path.join(src, "tools", "vuasm"))
    import vuasm
    failures = 0
    with tempfile.TemporaryDirectory(prefix="ps2-vu-game-") as tmp:
        p = lambda n: os.path.join(tmp, n)
        subprocess.run([vurecomp, iso, "--out", p("vu1.c"), "--list", p("list.txt"), "--report", p("r.json")], check=True)
        rep = json.load(open(p("r.json")))
        got = {"images": rep["images"], "instructions": rep["instructions"],
               "rejected_instructions": rep["rejected_instructions"], "[d bit]": rep["mnemonics"].get("[d bit]", 0)}
        for k, v in BASELINE.items():
            ok = got[k] == v
            failures += not ok
            print(f"[{' OK ' if ok else 'FAIL'}] census {k}: {got[k]} (baseline {v})")
        print(f"       mnemonics: {len(rep['mnemonics'])}, estimated FMAC stall cycles: {rep['estimated_stall_cycles']}")
        # round trip through the assembler
        c = open(p("vu1.c")).read()
        arrays = {m.group(1): bytes(int(x) for x in m.group(2).replace("\n", "").split(","))
                  for m in re.finditer(r"static const uint8_t (\w+)_code\[\d+\] = \{(.*?)\};", c, re.S)}
        bases = {m.group(2): int(m.group(1), 16) for m in re.finditer(r"\{0x([0-9a-f]+)u, \d+u, (\w+)_code", c)}
        sections, cur = {}, None
        for line in open(p("list.txt")):
            if line.startswith("== "):
                cur = line[3:].strip()
                sections[cur] = []
            else:
                sections[cur].append(line.rstrip("\n"))
        rows = vuasm.load_defs(os.path.join(src, "engine", "vu"))
        bad = 0
        for name, lines in sections.items():
            pairs = vuasm.assemble(rows, lines, bases[name])
            if b"".join(struct.pack("<II", a, b) for a, b in pairs) != arrays[name]:
                bad += 1
                print(f"  round trip differs: {name}")
        n = sum(len(v) for v in sections.values())
        failures += bad != 0
        print(f"[{' OK ' if bad == 0 else 'FAIL'}] assembler round trip: {len(sections)} images, {n} instructions, {bad} different")
        # compile, link, smoke run
        rt = os.path.join(src, "engine", "runtime")
        subprocess.run([cc, "-std=c11", "-O0", "-w", "-I" + os.path.join(src, "engine"), p("vu1.c"),
                        os.path.join(src, "tests", "vu", "vu_game_smoke.c"), os.path.join(rt, "ps2_vu1.c"),
                        os.path.join(rt, "ps2_fpu.c"), os.path.join(src, "engine", "graphics", "ps2_gs.c"),
                        "-o", p("smoke")], check=True)
        res = subprocess.run([p("smoke")], capture_output=True, text=True, timeout=600)
        ok = res.returncode == 0
        failures += not ok
        print(f"[{' OK ' if ok else 'FAIL'}] generated C compiled and run: {res.stdout.strip()}{res.stderr.strip()}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
