#!/usr/bin/env python3
# FR : Construit les tables de la variante « PAL 60 Hz » de Budokai 2 et 3 (DEC-212).
#      Ces moteurs savent déjà tourner à 50 ou 60 Hz : un octet dit la norme vidéo
#      et chaque durée en dépend (pas 1,2 en PAL, 1,0 sinon). La table remet les
#      immédiats de la branche PAL à ceux de la branche 60 Hz du même code.
"""dbz23_pal60.py: code-variant tables "PAL 60 Hz" of Budokai 2 and 3 (DEC-212).

usage: tools/dbz23_pal60.py SLES-51839|SLES-52730|SLES-53346 image recomp.json > games/dbz_budokai/dbz_pal60_ID.inc

image: the game's ELF, or the image.bin that ps2-recomp writes; recomp.json: its report.

Budokai 2 and 3 have one code for both video systems: a byte (MODE, read
through gp) holds the sceGsResetGraph mode, 3 for PAL. Everything that depends
on the frame rate tests it: the PAL branch takes 1.2 where the other takes 1.0.
 1. every read of the byte followed by the LUI/ORI pair of 1.2: 1.2 -> 1.0;
 2. the few other branches and the counts only the PAL code has: EXTRA, read one
    by one (the Japanese version of the same code gives the 60 Hz value);
 3. the reads that set the video output (registers, GIF tags) stay PAL.
A read of the byte that is neither found by 1 nor listed stops the tool.
"""
import json
import struct
import sys

from dbz_pal60 import load as load_elf, sx

LUI, ORI, ADDIU, SLTI = 0x0f, 0x0d, 0x09, 0x0a
NEVER = 0x7fff  # a mode no video system has: the test of the PAL branch fails


def load(path):
    d = open(path, 'rb').read(12)
    if d[:8] != b'PS2IMG01':
        return load_elf(path)
    d, words, p = open(path, 'rb').read(), {}, 12
    for _ in range(struct.unpack_from('<I', d, 8)[0]):
        va, _mem, size = struct.unpack_from('<3I', d, p)
        p += 12
        for k in range(0, size - 3, 4):
            words[va + k] = struct.unpack_from('<I', d, p + k)[0]
        p += size
    return words


def gp_of(w):
    """gp as the entry code sets it."""
    regs = {}
    for a in range(0x100008, 0x100200, 4):
        x = w.get(a, 0)
        op, rs, rt = x >> 26, x >> 21 & 31, x >> 16 & 31
        if op == LUI:
            regs[rt] = (x & 0xffff) << 16
        elif op == ADDIU and rs in regs:
            regs[rt] = regs[rs] + sx(x & 0xffff)
        elif op == 0 and x & 63 in (0x21, 0x25, 0x2d) and rs in regs and rt == 0:
            regs[x >> 11 & 31] = regs[rs]
        if regs.get(28, 0) & 0xffff:
            return regs[28]
    sys.exit('dbz23_pal60: gp not found')


# address of the byte; reads that stay PAL (video output, a debug menu); {address: (PAL immediate, 60 Hz immediate)}
B2_FRAMES = {a: (25, 30) for a in (0x235ecc, 0x23600c, 0x2369f8, 0x23742c, 0x2379b0, 0x237cc0, 0x237e1c, 0x237ea8)}
GAMES = {
    'SLES-51839': dict(mode=0x3a4378, video=(0x12e3e8, 0x14b2ac, 0x1a73dc, 0x1bcc8c, 0x27fc50, 0x2a45ec), extra={
        **B2_FRAMES,                                        # fades and waits counted in frames
        0x145c30: (3, NEVER), 0x14b2d0: (3, NEVER),         # 59.94 / 50 for the movies, 60 / 50
        0x281bf4: (8, 10), 0x289840: (8, 10),               # lengths
        0x289728: (-75, -63), 0x289760: (75, 63),           # steps
        0x282bb4: (3, NEVER), 0x282f24: (3, NEVER), 0x2a9d34: (3, NEVER),  # lengths x 5/6
        0x2aa600: (0x4186, 0x4160), 0x2aa604: (0x6667, 0), 0x2aa800: (0x4186, 0x4160), 0x2aa804: (0x6667, 0),  # 16.8 -> 14
        0x2abcc0: (0x41c7, 0x41f0), 0x2abcc4: (0xffff, 0),  # 25 -> 30
        0x2ad0e4: (0x41c7, 0x41f0), 0x2ad0e8: (0xffff, 0), 0x2ad23c: (0x41c7, 0x41f0), 0x2ad240: (0xffff, 0),
        0x2ac390: (0x40c0, 0x40a0), 0x2ac61c: (0x40c0, 0x40a0), 0x2accbc: (0x40c0, 0x40a0),  # x 5 / 6 -> x 5 / 5
        0x2b03d4: (0x40c0, 0x40a0), 0x2b04bc: (0x40c0, 0x40a0)}),
    'SLES-53346': dict(mode=0x42d1f4, video=(0x12f448, 0x12f500, 0x12f510, 0x14a13c, 0x14a270), extra={
        0x143000: (3, NEVER), 0x14a160: (3, NEVER), 0x245da0: (25, 30), 0x245e50: (25, 30),
        **{a: (0x4248, 0x4270) for a in (0x2f7bf4, 0x2f7cf4, 0x2f7d34, 0x2f7d90, 0x2f7e10)}}),  # title logos: 50 -> 60 frames
    'SLES-52730': dict(mode=0x473d74, video=(0x12e968, 0x12ea20, 0x12ea30, 0x148e3c, 0x148f70, 0x2e46c4), extra={
        0x1424b0: (3, NEVER), 0x148e60: (3, NEVER), 0x240b60: (25, 30), 0x240c10: (25, 30),
        **{a: (0x4248, 0x4270) for a in (0x2ebcb4, 0x2ebdb4, 0x2ebdf4, 0x2ebe50, 0x2ebed0)}}),
}


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in GAMES:
        sys.exit(__doc__)
    game, w = GAMES[sys.argv[1]], load(sys.argv[2])
    starts = sorted(int(x, 16) for x in json.load(open(sys.argv[3]))['emitted'])
    gp, table, listed = gp_of(w), {}, set(game['extra'])
    for a in range(starts[0], starts[-1], 4):
        x = w.get(a, 0)
        if x >> 26 != 0x20 or x >> 21 & 31 != 28 or gp + sx(x & 0xffff) != game['mode'] or a in game['video']:
            continue
        pair = None
        for b in range(a + 4, a + 124, 4):
            if w[b] >> 26 == LUI and w[b] & 0xffff == 0x3f99:
                pair = next(((b, c) for c in range(b + 4, b + 32, 4)
                             if w[c] >> 26 == ORI and w[c] & 0xffff == 0x999a and w[c] >> 21 & 31 == w[b] >> 16 & 31), None)
                break
        near = any(a < e <= a + 40 for e in listed)
        if pair and not near:
            table[pair[0]] = (w[pair[0]] & 0xffff0000 | 0x3f80, '1.2 -> 1')
            table[pair[1]] = (w[pair[1]] & 0xffff0000, '1.2 -> 1, low')
        elif not near:
            sys.exit('dbz23_pal60: the read of the video mode at %08x is not known' % a)
    for a, (old, new) in game['extra'].items():
        if w[a] >> 26 not in (LUI, ORI, ADDIU, SLTI) or w[a] & 0xffff != old & 0xffff:
            sys.exit('dbz23_pal60: %08x is %08x, not the immediate %d: another version?' % (a, w[a], old))
        table[a] = (w[a] & 0xffff0000 | new & 0xffff, '%d -> %d' % (old, new) if abs(old) < 1000 and new != NEVER else 'PAL branch off' if new == NEVER else 'float')
    print('/* Generated by tools/dbz23_pal60.py (DEC-212): code variant "PAL 60 Hz" of %s.' % sys.argv[1])
    print(' * FR : variante « PAL 60 Hz » : la branche 60 Hz du même code, image PAL gardée.')
    print(' * {address, word, replacement word, LUI low bits} */')
    for a in sorted(table):
        print('    {0x%08xu, 0x%08xu, 0x%08xu, 0x0000u}, /* %s */' % (a, w[a], table[a][0], table[a][1]))
    print('%s: %d words' % (sys.argv[1], len(table)), file=sys.stderr)


if __name__ == '__main__':
    main()
