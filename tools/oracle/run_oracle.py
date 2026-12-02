#!/usr/bin/env python3
# FR : Lance la comparaison des désassembleurs (ctest).
"""ctest driver: cross-check ps2-disasm with llvm-objdump and, when
available, GNU objdump -m mips:5900 (binutils-multiarch) on SLPS-25174.

Usage: run_oracle.py <path-to-ps2-disasm>
Needs PS2_TEST_ISO_SLPS25174 (path to the user's ISO) and llvm-objdump.
Exits 77 (ctest SKIP) when either is missing. Fails if any reached-code word
disagrees with LLVM on a standard MIPS III instruction.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))

def main():
    iso = os.environ.get("PS2_TEST_ISO_SLPS25174")
    if not iso or not shutil.which("llvm-objdump"):
        print("SKIP: PS2_TEST_ISO_SLPS25174 or llvm-objdump missing")
        return 77
    with tempfile.TemporaryDirectory(prefix="ps2-oracle-") as tmp:
        elf, linear, listing = (os.path.join(tmp, n) for n in ("boot.elf", "linear.txt", "listing.txt"))
        subprocess.run([sys.argv[1], iso, "--elf-out", elf, "--linear", linear, "--listing", listing,
                        "--stats", os.path.join(tmp, "stats.json")], check=True)
        compare = os.path.join(HERE, "compare_llvm.py")
        print("== reached code only ==", flush=True)
        rc = subprocess.run([sys.executable, "-I", compare, elf, linear, "--code-only", listing]).returncode
        print("== whole segment (informational) ==", flush=True)
        subprocess.run([sys.executable, "-I", compare, elf, linear])
        gnu_ok = False
        if shutil.which("objdump"):
            probe = subprocess.run(["objdump", "--help"], capture_output=True, text=True).stdout
            gnu_ok = "mips:5900" in probe
        if not gnu_ok:
            print("GNU objdump without mips:5900: R5900 oracle skipped (install binutils-multiarch)")
            return rc
        gnu = os.path.join(HERE, "compare_gnu.py")
        print("== GNU mips:5900, reached code only ==", flush=True)
        rc |= subprocess.run([sys.executable, "-I", gnu, elf, linear, "--code-only", listing]).returncode
        print("== GNU mips:5900, whole segment (informational) ==", flush=True)
        subprocess.run([sys.executable, "-I", gnu, elf, linear], stdout=subprocess.PIPE)
        return rc

if __name__ == "__main__":
    sys.exit(main())
