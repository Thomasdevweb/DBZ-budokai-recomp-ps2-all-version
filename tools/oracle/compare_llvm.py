#!/usr/bin/env python3
# FR : Compare notre désassembleur à llvm-objdump.
"""Cross-check ps2-disasm against llvm-objdump on standard MIPS III words.

Usage: compare_llvm.py <program.elf> <ps2-disasm --linear output> [--code-only <listing>]

With --code-only, only words that ps2-disasm's analysis placed in functions
(from its --listing output) are compared; data words are skipped.

LLVM has no R5900 support, so it is only an oracle for instructions that
exist identically in MIPS III. Words that our decoder marks EE-specific,
MIPS IV, COP2 (VU0) or EE-specific COP1 are excluded. Mnemonic aliases used
by LLVM (move, b, beqz, nop...) are mapped to base instructions.
Exit status 0 if no disagreement on comparable words.
"""
import collections
import re
import subprocess
import sys

ALIASES = {
    "nop": {"sll"}, "ssnop": {"sll"}, "ehb": {"sll"}, "move": {"or", "addu", "daddu"},
    "b": {"beq", "bgez"}, "beqz": {"beq"}, "bnez": {"bne"}, "beqzl": {"beql"}, "bnezl": {"bnel"},
    "bal": {"bgezal"}, "negu": {"subu"}, "neg": {"sub"}, "not": {"nor"}, "dnegu": {"dsubu"},
    "dneg": {"dsub"}, "jalr.hb": {"jalr"}, "jr.hb": {"jr"}, "sync": {"sync", "sync.p"},
    "dmfc0": {"mfc0"}, "dmtc0": {"mtc0"},
    # Naming only: the EE manual calls FPU compare funct 0x34/0x36 C.LT.S/C.LE.S,
    # generic MIPS names them c.olt.s/c.ole.s (same encoding).
    "c.olt.s": {"c.lt.s"}, "c.ole.s": {"c.le.s"},
}

# LLVM decodes MIPS32r2/MIPS64r2 rotates (shift words with a non-zero rs/sa
# selector bit) even with --mcpu=mips3; the R5900 has no rotate. Such words
# are non-canonical shifts for us. They are counted apart, not hidden.
NONCANONICAL = {("srlv", "rotrv"), ("srl", "rotr"), ("dsrlv", "drotrv"), ("dsrl", "drotr"),
                ("dsrl32", "drotr32"), ("jalr", "jr")}  # jalr with rd=$zero printed as jr

# Our mnemonics that are EE-specific or absent from LLVM's MIPS III model.
EXCLUDE_PREFIX = ("v", "q", "p", "lq", "sq", "mfsa", "mtsa", "mult1", "multu1", "div1", "divu1",
                  "madd", "msub", "mfhi1", "mflo1", "mthi1", "mtlo1", "movz", "movn", "pref",
                  "ei", "di", "cfc2", "ctc2", "bc2", "adda.s", "suba.s", "mula.s", "rsqrt.s",
                  "max.s", "min.s", "sqrt.s", "mtsab", "mtsah", "plzcw")

def main():
    elf, linear = sys.argv[1], sys.argv[2]
    code = None
    if len(sys.argv) > 4 and sys.argv[3] == "--code-only":
        code = set()
        for line in open(sys.argv[4]):
            m = re.match(r"    ([0-9a-f]{8})  [0-9a-f]{8}  ", line)
            if m:
                code.add(int(m.group(1), 16))
    ours = {}
    for line in open(linear):
        addr, word, text = line.rstrip("\n").split(" ", 2)
        ours[int(addr, 16)] = (int(word, 16), text.split()[0] if text else "")
    out = subprocess.run(["llvm-objdump", "-d", "--triple=mips64el", "--mcpu=mips3", "-z", elf],
                         capture_output=True, text=True, check=True).stdout
    pat = re.compile(r"^\s*([0-9a-f]+):\s+(?:[0-9a-f]{2} ){4}\s*(\S+)")
    stats = collections.Counter()
    pairs = collections.Counter()
    samples = {}
    for line in out.splitlines():
        m = pat.match(line)
        if not m:
            continue
        addr, mn = int(m.group(1), 16), m.group(2)
        if addr not in ours or (code is not None and addr not in code):
            continue
        word, our = ours[addr]
        if our == ".word":
            stats["ours-reserved"] += 1
            pairs[("(reserved)", mn)] += 1
            continue
        if our.startswith(EXCLUDE_PREFIX):
            stats["excluded-ee"] += 1
            continue
        if mn == "<unknown>":
            stats["llvm-unknown"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
            continue
        base = our.split(".")[0] if our.startswith(("c.", "cvt.")) is False else our
        expected = ALIASES.get(mn, {mn})
        if our in expected or base in expected:
            stats["agree"] += 1
        elif (our, mn) in NONCANONICAL:
            stats["noncanonical"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
        else:
            stats["disagree"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
    print("summary:", dict(stats))
    print("disagreements / unknowns by (ours, llvm):")
    for (a, b), n in pairs.most_common():
        s = samples.get((a, b))
        extra = f" e.g. {s[0]:08x}: {s[1]:08x}" if s else ""
        print(f"  {n:7d}  {a:12s} {b:14s}{extra}")
    return 0 if stats["disagree"] == 0 else 1

if __name__ == "__main__":
    sys.exit(main())
