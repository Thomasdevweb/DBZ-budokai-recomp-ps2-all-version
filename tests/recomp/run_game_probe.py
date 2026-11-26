#!/usr/bin/env python3
"""Phase 3 validation on the real game (SLPS-25174).

Usage: run_game_probe.py <ps2-recomp> <c-compiler> <source-dir>

Recompiles every discovered EE function of the ISO named by
PS2_TEST_ISO_SLPS25174 to C (ps2-recomp --select all), compiles it natively
with the probe harness (tests/recomp/libc_probe.c) and checks that the
expected libc routines are identified, each correct on 1000 random inputs.
Exit 77 (skipped) without the ISO. Generated files stay in a temporary
directory that is removed afterwards (derived from the game: never kept).
"""
import os
import re
import subprocess
import sys
import tempfile

# Identified once by behaviour, then frozen here as a regression baseline.
EXPECTED = {
    ("00118b20", "memcmp"), ("00118bb8", "memcpy"), ("00118c68", "memcpy"), ("00118d70", "memset"),
    ("0011a3a8", "strcasecmp"), ("0011a5b0", "strcmp"), ("0011a6f8", "strcpy"), ("0011a810", "strlen"),
    ("0011aaf8", "strncmp"),
}


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    recomp, cc, src = sys.argv[1:]
    iso = os.environ.get("PS2_TEST_ISO_SLPS25174")
    if not iso:
        print("SKIP: PS2_TEST_ISO_SLPS25174 not set")
        return 77
    with tempfile.TemporaryDirectory(prefix="ps2-probe-") as tmp:
        module, image, probe = (os.path.join(tmp, n) for n in ("module.c", "image.bin", "probe"))
        subprocess.run([recomp, iso, "--select", "all", "--out", module, "--image-out", image,
                        "--report", os.path.join(tmp, "report.json")], check=True)
        engine = os.path.join(src, "engine")
        subprocess.run([cc, "-std=c11", "-O1", "-DPS2_BUDGET", "-I" + engine, module,
                        os.path.join(src, "tests", "recomp", "libc_probe.c"),
                        os.path.join(engine, "runtime", "ps2_runtime.c"), os.path.join(engine, "runtime", "ps2_fpu.c"), os.path.join(engine, "runtime", "ps2_vu0.c"),
                        "-o", probe], check=True)
        proc = subprocess.run([probe, image], capture_output=True, text=True)
    print(proc.stdout, end="")
    print(proc.stderr, end="", file=sys.stderr)
    found = set(re.findall(r"^MATCH ([0-9a-f]{8}) (\w+) \(1000/1000", proc.stdout, re.M))
    missing, extra = EXPECTED - found, found - EXPECTED
    for f, n in sorted(missing):
        print(f"MISSING expected identification {n} at {f}")
    for f, n in sorted(extra):
        print(f"NEW identification {n} at {f} (update EXPECTED after review)")
    return 0 if proc.returncode == 0 and not missing and not extra else 1


if __name__ == "__main__":
    sys.exit(main())
