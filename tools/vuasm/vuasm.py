#!/usr/bin/env python3
# FR : Assembleur VU pour les tests.
"""VU micro-mode assembler for the project's tests and homebrew (DEC-017).

Usage: vuasm.py <defs-dir> <input.vsm> <output> [--base 0xADDR] [--c-array NAME | --vif-mpg NAME]

The syntax is the text printed by ps2-vurecomp --list (engine/vu/vu_isa.cpp),
one instruction pair per line:

    mulabc.xyzw ACC, vf1, vf20.x | iaddiu vi1, vi0, 0x8
    nop [e] | move.none vf0, vf0
    nop | loi 0x3f800000            ; lower word = I immediate (I bit)
    nop | nop                       ; lower "nop" = move.none vf0, vf0

`label:` lines define branch targets; targets may also be absolute byte
addresses. `;` or `#` start a comment. The encodings are read from
engine/vu/vu_upper.def and vu_lower.def (the same table as the decoder);
every assembled word is checked against its table row. With --c-array, the
output is a C array (`static const uint32_t NAME[] = {lower, upper, ...}`)
instead of raw little-endian bytes. With --vif-mpg, it is a 16-byte aligned
`static const u32 NAME[]` holding a VIF NOP, the MPG command and the code,
padded with NOPs to a quadword: a chunk that DMA channel 1 can send as is,
and that ps2-vurecomp finds in the executable.
"""
import os
import re
import struct
import sys


def load_defs(d):
    rows = {}
    for fn, kind in (("vu_upper.def", "U"), ("vu_lower.def", "L")):
        for line in open(os.path.join(d, fn)):
            m = re.match(r'\s*' + kind + r'\((\w+), "(\w+)", (0x[0-9a-f]+)u, (0x[0-9a-f]+)u\)', line)
            if m:
                rows[(kind, m.group(2))] = (int(m.group(3), 16), int(m.group(4), 16))
    return rows


LANES = "xyzw"


class AsmError(Exception):
    pass


def num(tok):
    try:
        return int(tok, 0)
    except ValueError:
        raise AsmError(f"number expected: {tok!r}")


def reg(tok, prefix):
    m = re.fullmatch(prefix + r"(\d+)", tok)
    if not m or int(m.group(1)) > (31 if prefix == "vf" else 15):
        raise AsmError(f"{prefix} register expected: {tok!r}")
    return int(m.group(1))


def vf_lane(tok):
    m = re.fullmatch(r"vf(\d+)\.([xyzw])", tok)
    if not m or int(m.group(1)) > 31:
        raise AsmError(f"vfN.lane expected: {tok!r}")
    return int(m.group(1)), LANES.index(m.group(2))


def dest_bits(s):
    if s == "none":
        return 0
    d = 0
    for ch in s:
        if ch not in LANES:
            raise AsmError(f"bad dest .{s}")
        d |= 8 >> LANES.index(ch)
    return d


def split_ops(text):
    return [t.strip() for t in text.split(",")] if text.strip() else []


def F(v, lo, n):
    return (v & ((1 << n) - 1)) << lo


# upper arithmetic forms, by mnemonic suffix
FAMS = ["madd", "msub", "mini", "max", "mul", "add", "sub"]
FORMS = {"": ("vec", False), "bc": ("bc", False), "q": ("q", False), "i": ("i", False),
         "a": ("vec", True), "abc": ("bc", True), "aq": ("q", True), "ai": ("i", True)}


def arith_form(mn):
    for f in FAMS:
        if mn.startswith(f) and mn[len(f):] in FORMS:
            return FORMS[mn[len(f):]]
    return None


def asm_upper(rows, text):
    flags = 0
    m = re.search(r"\[([emdt]+)\]", text)
    if m:
        for ch in m.group(1):
            flags |= {"e": 1 << 30, "m": 1 << 29, "d": 1 << 28, "t": 1 << 27}[ch]
        text = text[:m.start()] + text[m.end():]
    head, _, ops = text.strip().partition(" ")
    mn, _, dsuf = head.partition(".")
    if ("U", mn) not in rows:
        raise AsmError(f"unknown upper instruction {mn!r}")
    mask, w = rows[("U", mn)]
    d = dest_bits(dsuf) if dsuf else 0
    o = split_ops(ops)
    form = arith_form(mn)
    if mn == "nop":
        pass
    elif mn == "clipw":
        w |= F(reg(o[0], "vf"), 11, 5) | F(reg(o[1].removesuffix(".w"), "vf"), 16, 5)
    elif mn == "abs" or mn.startswith(("ftoi", "itof")):
        w |= F(d, 21, 4) | F(reg(o[0], "vf"), 16, 5) | F(reg(o[1], "vf"), 11, 5)
    elif mn in ("opmula", "opmsub"):
        w |= F(d, 21, 4) | F(reg(o[1], "vf"), 11, 5) | F(reg(o[2], "vf"), 16, 5)
        if mn == "opmsub":
            w |= F(reg(o[0], "vf"), 6, 5)
    elif form:
        kind, acc = form
        if len(o) != 3:
            raise AsmError(f"{mn}: three operands expected")
        w |= F(d, 21, 4) | F(reg(o[1], "vf"), 11, 5)
        if acc:
            if o[0] != "ACC":
                raise AsmError(f"{mn}: ACC expected")
        else:
            w |= F(reg(o[0], "vf"), 6, 5)
        if kind == "vec":
            w |= F(reg(o[2], "vf"), 16, 5)
        elif kind == "bc":
            r, lane = vf_lane(o[2])
            w |= F(r, 16, 5) | lane
        elif o[2] != ("Q" if kind == "q" else "I"):
            raise AsmError(f"{mn}: {'Q' if kind == 'q' else 'I'} expected")
    else:
        raise AsmError(f"upper {mn}: form not handled")
    if (w & mask) != rows[("U", mn)][1]:
        raise AsmError(f"{mn}: operands conflict with the opcode bits")
    return w | flags


# lower operand layouts (see vu_isa.cpp fmt_lower)
LOWER = {
    "lq": ["vf:16", "mem:11"], "sq": ["vf:11", "mem:16"],
    "lqi": ["vf:16", "inc:11"], "lqd": ["vf:16", "dec:11"], "sqi": ["vf:11", "inc:16"], "sqd": ["vf:11", "dec:16"],
    "ilw": ["vi:16", "mem:11"], "isw": ["vi:16", "mem:11"], "ilwr": ["vi:16", "ind:11"], "iswr": ["vi:16", "ind:11"],
    "iadd": ["vi:6", "vi:11", "vi:16"], "isub": ["vi:6", "vi:11", "vi:16"], "iand": ["vi:6", "vi:11", "vi:16"],
    "ior": ["vi:6", "vi:11", "vi:16"], "iaddi": ["vi:16", "vi:11", "imm5"], "iaddiu": ["vi:16", "vi:11", "imm15"],
    "isubiu": ["vi:16", "vi:11", "imm15"],
    "div": ["Q", "fsf", "ftf"], "rsqrt": ["Q", "fsf", "ftf"], "sqrt": ["Q", "ftf"], "waitq": [], "waitp": [],
    "move": ["vf:16", "vf:11"], "mr32": ["vf:16", "vf:11"], "mfir": ["vf:16", "vi:11"], "mtir": ["vi:16", "fsf"],
    "xtop": ["vi:16"], "xitop": ["vi:16"], "fcget": ["vi:16"], "xgkick": ["vi:11"],
    "fcand": ["vi1", "imm24"], "fcor": ["vi1", "imm24"], "fceq": ["vi1", "imm24"], "fcset": ["imm24"],
    "fmand": ["vi:16", "vi:11"], "fmeq": ["vi:16", "vi:11"], "fmor": ["vi:16", "vi:11"],
    "fsand": ["vi:16", "imm12"], "fseq": ["vi:16", "imm12"], "fsor": ["vi:16", "imm12"], "fsset": ["imm12"],
    "b": ["target"], "bal": ["vi:16", "target"], "ibeq": ["vi:16", "vi:11", "target"], "ibne": ["vi:16", "vi:11", "target"],
    "ibgez": ["vi:11", "target"], "ibgtz": ["vi:11", "target"], "iblez": ["vi:11", "target"], "ibltz": ["vi:11", "target"],
    "jr": ["vi:11"], "jalr": ["vi:16", "vi:11"],
}


def asm_lower(rows, text, pc, labels):
    text = text.strip()
    head, _, ops = text.partition(" ")
    mn, _, dsuf = head.partition(".")
    if mn == "loi":
        return num(ops.strip()) & 0xffffffff, True
    if mn == "nop" and not ops.strip():  # canonical lower no-op: move.none vf0, vf0
        return 0x8000033c, False
    if ("L", mn) not in rows or mn not in LOWER:
        raise AsmError(f"unknown or unsupported lower instruction {mn!r}")
    mask, w = rows[("L", mn)]
    if dsuf:
        w |= F(dest_bits(dsuf), 21, 4)
    o = split_ops(ops)
    layout = LOWER[mn]
    if len(o) != len(layout):
        raise AsmError(f"{mn}: {len(layout)} operands expected")
    for kind, tok in zip(layout, o):
        k, _, pos = kind.partition(":")
        if k == "vf":
            w |= F(reg(tok, "vf"), int(pos), 5)
        elif k == "vi":
            w |= F(reg(tok, "vi"), int(pos), 5)
        elif k == "mem":
            m = re.fullmatch(r"(-?\w+)\((vi\d+)\)", tok)
            if not m:
                raise AsmError(f"imm(viN) expected: {tok!r}")
            imm = num(m.group(1))
            if not -1024 <= imm <= 1023:
                raise AsmError(f"offset out of range: {imm}")
            w |= F(imm, 0, 11) | F(reg(m.group(2), "vi"), int(pos), 5)
        elif k in ("inc", "dec", "ind"):
            pat = {"inc": r"\((vi\d+)\+\+\)", "dec": r"\(--(vi\d+)\)", "ind": r"\((vi\d+)\)"}[k]
            m = re.fullmatch(pat, tok)
            if not m:
                raise AsmError(f"bad address form {tok!r}")
            w |= F(reg(m.group(1), "vi"), int(pos), 5)
        elif k == "fsf":
            r, lane = vf_lane(tok)
            w |= F(r, 11, 5) | F(lane, 21, 2)
        elif k == "ftf":
            r, lane = vf_lane(tok)
            w |= F(r, 16, 5) | F(lane, 23, 2)
        elif k == "imm5":
            v = num(tok)
            if not -16 <= v <= 15:
                raise AsmError(f"imm5 out of range: {v}")
            w |= F(v, 6, 5)
        elif k == "imm15":
            v = num(tok)
            if not 0 <= v <= 0x7fff:
                raise AsmError(f"imm15 out of range: {v}")
            w |= F(v, 0, 11) | F(v >> 11, 21, 4)
        elif k == "imm12":
            v = num(tok)
            w |= F(v, 0, 11) | F(v >> 11, 21, 1)
        elif k == "imm24":
            w |= F(num(tok), 0, 24)
        elif k == "target":
            t = labels[tok] if tok in labels else num(tok)
            off = (t - (pc + 8)) // 8
            if (t - pc) % 8 or not -1024 <= off <= 1023:
                raise AsmError(f"branch target out of range: {tok}")
            w |= F(off, 0, 11)
        elif k in ("Q", "vi1"):
            if tok != k:
                raise AsmError(f"{k} expected, got {tok!r}")
    if (w & mask) != rows[("L", mn)][1]:
        raise AsmError(f"{mn}: operands conflict with the opcode bits")
    return w, False


def assemble(rows, lines, base):
    body, labels, pc = [], {}, base
    for n, line in enumerate(lines, 1):
        line = re.split(r"[;#]", line, maxsplit=1)[0].strip()
        if not line:
            continue
        if re.fullmatch(r"\w+:", line):
            labels[line[:-1]] = pc
            continue
        if re.fullmatch(r"[0-9a-f]{5}: .*", line):  # listing address prefix
            line = line[7:]
        body.append((n, line, pc))
        pc += 8
    out = []
    for n, line, pc in body:
        if "|" not in line:
            raise AsmError(f"line {n}: 'upper | lower' expected")
        up, lo = line.split("|", 1)
        try:
            lw, ibit = asm_lower(rows, lo, pc, labels)
            uw = asm_upper(rows, up) | (1 << 31 if ibit else 0)
        except AsmError as e:
            raise AsmError(f"line {n}: {e}")
        out.append((lw, uw))
    return out


def main():
    args = sys.argv[1:]
    base, carray = 0, None
    if "--base" in args:
        i = args.index("--base"); base = int(args[i + 1], 0); del args[i:i + 2]
    vifmpg = None
    if "--c-array" in args:
        i = args.index("--c-array"); carray = args[i + 1]; del args[i:i + 2]
    if "--vif-mpg" in args:
        i = args.index("--vif-mpg"); vifmpg = args[i + 1]; del args[i:i + 2]
    if len(args) != 3:
        print(__doc__)
        return 2
    rows = load_defs(args[0])
    try:
        pairs = assemble(rows, open(args[1]).read().splitlines(), base)
    except AsmError as e:
        print(f"vuasm: {args[1]}: {e}", file=sys.stderr)
        return 1
    if vifmpg:
        if len(pairs) > 256 or base % 8:
            print("vuasm: --vif-mpg: at most 256 instructions, 8-byte aligned base", file=sys.stderr)
            return 1
        words = [0, 0x4a << 24 | (len(pairs) & 0xff) << 16 | base // 8]  # VIF NOP, MPG num, addr
        for lw, uw in pairs:
            words += [lw, uw]
        while len(words) % 4:
            words.append(0)  # VIF NOP padding to a quadword
        body = ",\n".join("    " + ", ".join(f"0x{x:08x}u" for x in words[k:k + 4]) for k in range(0, len(words), 4))
        open(args[2], "w").write(f"/* generated by tools/vuasm/vuasm.py from {os.path.basename(args[1])}:\n"
                                 f" * VIF NOP, MPG ({len(pairs)} instructions at {base:#x}), code, NOP padding */\n"
                                 f"static const u32 {vifmpg}[] __attribute__((aligned(16))) = {{\n{body}\n}};\n")
    elif carray:
        words = ",\n".join(f"    0x{lw:08x}u, 0x{uw:08x}u" for lw, uw in pairs)
        open(args[2], "w").write(f"/* generated by tools/vuasm/vuasm.py from {os.path.basename(args[1])} */\n"
                                 f"static const uint32_t {carray}[] = {{\n{words}\n}};\n")
    else:
        open(args[2], "wb").write(b"".join(struct.pack("<II", lw, uw) for lw, uw in pairs))
    return 0


if __name__ == "__main__":
    sys.exit(main())
