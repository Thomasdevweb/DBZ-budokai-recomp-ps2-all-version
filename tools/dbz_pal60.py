#!/usr/bin/env python3
# FR : Construit la table de la variante « PAL 60 Hz » de Budokai 1 (DEC-130).
#      Compare l'exécutable US (60 Hz) et PAL (50 Hz), fonction par fonction,
#      et garde les immédiats que le PAL a compensés pour 50 Hz (60 -> 50,
#      1,0 -> 1,2 ...). Le résultat ne contient que des adresses et des mots
#      d'instruction (aucune donnée du jeu au-delà de ces immédiats).
"""dbz_pal60.py: code-variant table "PAL 60 Hz" of Dragon Ball Z Budokai (DEC-130).

usage: tools/dbz_pal60.py US.elf US-recomp.json PAL.elf PAL-recomp.json > games/dbz_budokai/dbz_pal60.inc

US.elf / PAL.elf: SLUS_205.91 and SLES_512.33 (build/ps2-disasm ISO --elf-out X.elf);
*-recomp.json: ps2-recomp reports (--select all --report) of the same discs
(only their "emitted" function list is read).

How the table is built:
 1. every US function is paired with its PAL twin: same instruction shapes
    (opcode and registers) exactly, or a near twin (difflib ratio > 0.85)
    near the same place in the code order;
 2. in the parts of a pair that match instruction by instruction, an
    immediate that differs is kept when the (US, PAL) pair is one of the 50 Hz
    compensations listed in FLOATS / INTS: frame counts scaled by 5/6
    (60 -> 50, 120 -> 100, 6 -> 5, 15 -> 12, 61 -> 51 ...), per-frame steps
    scaled by 6/5 (1.0 -> 1.2, 0.05 -> 0.0625). Other differences (screen
    height 448 -> 512, text and file numbers, layout) stay PAL;
 3. the LUI/ORI pairs of 1.2 that the PAL added (multiplications by 1.2 the US
    code does not have) become 1.0, an exact identity for the product.
The replacement word holds the US immediate. Every entry is checked by
ps2-recomp against the executable before use (all entries or none).
"""
import difflib
import json
import struct
import sys


def load(path):
    d = open(path, 'rb').read()
    phoff, = struct.unpack_from('<I', d, 28)
    phsz, phnum = struct.unpack_from('<HH', d, 42)
    words = {}
    for i in range(phnum):
        t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', d, phoff + i * phsz)
        if t == 1:
            for k in range(0, fs - 3, 4):
                words[va + k] = struct.unpack_from('<I', d, off + k)[0]
    return words


def funcs(report):
    e = sorted(int(x, 16) for x in json.load(open(report))['emitted'])
    return list(zip(e, e[1:]))


def shape(w):
    op = w >> 26
    if op == 0:
        return w & 0xfc00ffff
    if op in (2, 3):
        return w & 0xfc000000
    return w & 0xffff0000


def f32(bits):
    return struct.unpack('<f', struct.pack('<I', bits & 0xffffffff))[0]


def bits(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


LUI, ORI, ADDIU, SLTI = 0x0f, 0x0d, 0x09, 0x0a
# (US, PAL) float constants loaded by LUI (+ORI): 50 Hz compensations
FLOATS = {(60.0, 50.0), (120.0, 100.0), (6.0, 5.0), (15.0, 12.0), (1.0, 1.2), (0.05, 0.0625)}
# (US, PAL) integer immediates of ADDIU / SLTI
INTS = {(60, 50), (-60, -50), (61, 51), (121, 101), (80, 70), (140, 120), (120, 100), (-120, -100),
        (6, 5), (-6, -5), (15, 12)}


# PAL-only products by 1.2 found by counting (PAL 75 LUI 1.2, US 58: 14 changed
# from 1.0 in paired code + these 3), each checked by hand against its US twin
PAL_ONLY_12 = (0x00157554, 0x00159788, 0x00159b8c)


def lui_value(wm, a):
    """32-bit constant built by the LUI at a (and the ORI of the same register just after)."""
    w = wm[a]
    rt = (w >> 16) & 31
    v = (w & 0xffff) << 16
    for k in range(1, 6):
        n = wm.get(a + 4 * k, 0)
        if n >> 26 == ORI and (n >> 21) & 31 == rt and (n >> 16) & 31 == rt:
            return v | (n & 0xffff), a + 4 * k
    return v, None


def sx(v):
    return v - 0x10000 if v & 0x8000 else v


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    wu, we = load(sys.argv[1]), load(sys.argv[3])
    fu, fe = funcs(sys.argv[2]), funcs(sys.argv[4])
    U = [(a, b, [shape(wu.get(x, 0)) for x in range(a, b, 4)]) for a, b in fu]
    E = [(a, b, [shape(we.get(x, 0)) for x in range(a, b, 4)]) for a, b in fe]
    exact = {}
    for a, b, s in E:
        exact.setdefault(tuple(s), []).append((a, b))
    pairs, used, j0 = [], set(), 0
    for a, b, s in U:
        c = exact.get(tuple(s), [])
        if len(c) == 1 and c[0][0] not in used:
            pairs.append((a, b, c[0][0], c[0][1]))
            used.add(c[0][0])
        else:
            best = None
            for k in range(max(0, j0 - 40), min(len(E), j0 + 40)):
                ea, eb, es = E[k]
                if ea in used or abs(len(es) - len(s)) > max(8, len(s) // 5):
                    continue
                r = difflib.SequenceMatcher(None, s, es, autojunk=False).ratio()
                if r > 0.85 and (best is None or r > best[0]):
                    best = (r, ea, eb)
            if best:
                pairs.append((a, b, best[1], best[2]))
                used.add(best[1])
        if pairs:
            for k in range(max(0, j0 - 40), min(len(E), j0 + 400)):
                if E[k][0] == pairs[-1][2]:
                    j0 = k + 1
                    break
    table = {}  # PAL address -> (old word, new word, lo, note)

    def put(addr, old, new, lo, note):
        table[addr] = (old, new, lo, note)

    for a, b, e, eb in pairs:
        s = [shape(wu.get(x, 0)) for x in range(a, b, 4)]
        es = [shape(we.get(x, 0)) for x in range(e, eb, 4)]
        for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, s, es, autojunk=False).get_opcodes():
            if tag != 'equal':
                continue
            for d in range(i2 - i1):
                ua, pa = a + 4 * (i1 + d), e + 4 * (j1 + d)
                x, y = wu[ua], we[pa]
                if x == y:
                    continue
                op = x >> 26
                if op == LUI:
                    uv, _ = lui_value(wu, ua)
                    pv, pori = lui_value(we, pa)
                    key = (round(f32(uv), 4), round(f32(pv), 4))
                    if key not in {(round(p, 4), round(q, 4)) for p, q in FLOATS}:
                        continue
                    lo = uv & 0xffff
                    if pori is not None:  # the PAL ORI takes the US low bits, the LUI only its high bits
                        put(pori, we[pori], (we[pori] & 0xffff0000) | lo, 0, 'ori of %g -> %g' % (f32(pv), f32(uv)))
                        lo = 0
                    put(pa, y, (y & 0xffff0000) | (uv >> 16), lo, 'lui %g -> %g' % (f32(pv), f32(uv)))
                elif op in (ADDIU, SLTI) and (sx(x & 0xffff), sx(y & 0xffff)) in INTS:
                    put(pa, y, (y & 0xffff0000) | (x & 0xffff), 0,
                        '%s %d -> %d' % ('addiu' if op == ADDIU else 'slti', sx(y & 0xffff), sx(x & 0xffff)))
    # multiplications by 1.2 that only the PAL code has (script commands whose
    # US twin stores the value as it is, e.g. US 0x1572b0 / PAL 0x157550): 1.2 -> 1.0
    for a in PAL_ONLY_12:
        v, ori = lui_value(we, a)
        if v != bits(1.2) or ori is None:
            sys.exit('dbz_pal60: no LUI/ORI of 1.2 at %08x: not SLES-51233?' % a)
        put(a, we[a], (we[a] & 0xffff0000) | 0x3f80, 0, 'lui 1.2 -> 1 (PAL-only product)')
        put(ori, we[ori], we[ori] & 0xffff0000, 0, 'ori of 1.2 -> 1')
    print('/* Generated by tools/dbz_pal60.py (DEC-130): code variant "PAL 60 Hz" of SLES-51233.')
    print(' * FR : variante « PAL 60 Hz » : immédiats 50 Hz du PAL remis aux valeurs US (60 Hz).')
    print(' * {PAL address, PAL word, replacement word, LUI low bits} */')
    for addr in sorted(table):
        old, new, lo, note = table[addr]
        print('    {0x%08xu, 0x%08xu, 0x%08xu, 0x%04xu}, /* %s */' % (addr, old, new, lo, note))
    print('/* %d entries */' % len(table), file=sys.stderr)


if __name__ == '__main__':
    main()
