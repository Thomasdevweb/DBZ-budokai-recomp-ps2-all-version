#!/usr/bin/env python3
# FR : Compare notre désassembleur à GNU objdump.
"""Cross-check ps2-disasm against GNU objdump (-m mips:5900), an independent
R5900 disassembler from binutils (package binutils-multiarch).

Usage: compare_gnu.py <program.elf> <ps2-disasm --linear output> [--code-only <listing>]

Unlike the LLVM oracle, this covers EE-specific instructions (MMI, LQ/SQ,
SA, COP1 extensions, VU0 macro). Only mnemonics are compared, after mapping
documented naming differences. Exit 0 if no disagreement.
"""
import collections
import re
import subprocess
import sys

# GNU aliases -> our base mnemonics (naming only, same encoding).
ALIASES = {
    "nop": {"sll"}, "ssnop": {"sll"}, "ehb": {"sll"}, "move": {"or", "addu", "daddu", "paddub", "por"},
    "b": {"beq", "bgez"}, "beqz": {"beq"}, "bnez": {"bne"}, "beqzl": {"beql"}, "bnezl": {"bnel"},
    "bal": {"bgezal"}, "negu": {"subu"}, "neg": {"sub"}, "not": {"nor"}, "dnegu": {"dsubu"},
    "dneg": {"dsub"}, "li": {"addiu", "ori"}, "jalr": {"jalr"}, "jr": {"jr", "jalr"},
    "c.olt.s": {"c.lt.s"}, "c.ole.s": {"c.le.s"},
}

# Same encoding, different name. EE CVT.W.S always truncates, which GNU
# reflects by naming it trunc.w.s (semantics to honour in the recompiler).
NAMING = {("cvt.w.s", "trunc.w.s")}

# Known gap in GNU's R5900 model: the EE manual encodes SQRT.S as
# "sqrt.s fd, ft" (operand in bits 20..16, fs = 0); GNU only knows the generic
# MIPS form (operand in fs, ft = 0) and prints "c1" when ft != 0. Every
# occurrence in SLPS-25174 has fs = 0 with varying ft, consistent with the
# EE form.
GNU_MODEL_GAP = {("sqrt.s", "c1")}

def norm_ours(mn):
    # qmfc2/qmtc2/cfc2/ctc2 carry an interlock suffix in our output.
    for base in ("qmfc2", "qmtc2", "cfc2", "ctc2"):
        if mn == base + ".ni":
            return base
    return mn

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
    out = subprocess.run(["objdump", "-d", "-z", "-m", "mips:5900", "-EL", elf],
                         capture_output=True, text=True, check=True).stdout
    pat = re.compile(r"^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(\S+)")
    stats = collections.Counter()
    pairs = collections.Counter()
    samples = {}
    for line in out.splitlines():
        m = pat.match(line)
        if not m:
            continue
        addr, mn = int(m.group(1), 16), m.group(3)
        if addr not in ours or (code is not None and addr not in code):
            continue
        word, our = ours[addr]
        our = norm_ours(our)
        gnu_invalid = mn in (".word", "0x") or mn.startswith(".")
        if our == ".word" or gnu_invalid:
            key = "both-reserved" if (our == ".word" and gnu_invalid) else "reserved-mismatch"
            stats[key] += 1
            if key == "reserved-mismatch":
                pairs[(our, mn)] += 1
                samples.setdefault((our, mn), (addr, word))
            continue
        if our == mn or our in ALIASES.get(mn, set()):
            stats["agree"] += 1
        elif (our, mn) in NAMING or (mn.endswith(".") and our == mn[:-1]):  # empty VU dest
            stats["naming"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
        elif (our, mn) in GNU_MODEL_GAP and (word >> 11) & 31 == 0:
            stats["gnu-model-gap"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
        elif mn in ("c0", "c1", "c2"):
            # GNU's generic coprocessor form: it rejects non-zero reserved fields.
            stats["reserved-mismatch"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
        else:
            stats["disagree"] += 1
            pairs[(our, mn)] += 1
            samples.setdefault((our, mn), (addr, word))
    print("summary:", dict(stats))
    for (a, b), n in pairs.most_common():
        s = samples[(a, b)]
        print(f"  {n:7d}  {a:14s} {b:14s} e.g. {s[0]:08x}: {s[1]:08x}")
    bad = stats["disagree"] + stats["reserved-mismatch"]
    return 0 if bad == 0 else 1

if __name__ == "__main__":
    sys.exit(main())
