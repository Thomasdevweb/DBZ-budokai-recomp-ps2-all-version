#!/usr/bin/env python3
# FR : Remplace « module+0xdécalage » des piles de crash.log par le nom de
#      la fonction, pour nos propres modules (ps2-game.exe, game.dll ...).
"""crash_symbols.py: names for the stacks of a crash.log (ISSUE-148).

usage: tools/crash_symbols.py crash.log MODULE [MODULE ...]

MODULE: a PE file of ours (ps2-game.exe, game.dll, SDL3.dll ...) whose
symbols nm can read; its file name is matched against the stack lines
("  #3  ps2-game.exe+0x98ca8"). The offset is relative to the loaded
module (an RVA): the PE header's image base is added before the lookup.
Lines of other modules (system DLLs, graphics drivers) are kept as they are.
Needs nm (binutils, MSYS2 on Windows) in PATH.
"""
import bisect
import os
import re
import struct
import subprocess
import sys


def image_base(path):
    with open(path, 'rb') as f:
        head = f.read(4096)
    pe = struct.unpack_from('<I', head, 0x3c)[0]
    if head[pe:pe + 4] != b'PE\0\0':
        raise ValueError(f'{path}: not a PE file')
    magic = struct.unpack_from('<H', head, pe + 24)[0]
    return struct.unpack_from('<Q', head, pe + 48)[0] if magic == 0x20b else struct.unpack_from('<I', head, pe + 52)[0]


def symbols(path):
    out = subprocess.run(['nm', '-C', '--defined-only', path], capture_output=True, text=True, check=False).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[1] in 'tTwW':
            syms.append((int(parts[0], 16), parts[2]))
    syms.sort()
    return syms


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    mods = {}
    for m in sys.argv[2:]:
        syms = symbols(m)
        mods[os.path.basename(m).lower()] = (image_base(m), [a for a, _ in syms], [n for _, n in syms])
    line_re = re.compile(r'^(\s*#\d+\s+)(\S+)\+0x([0-9a-fA-F]+)\s*$')
    with open(sys.argv[1], encoding='utf-8', errors='replace') as f:
        for line in f:
            m = line_re.match(line.rstrip('\n'))
            mod = mods.get(m.group(2).lower()) if m else None
            if not mod:
                sys.stdout.write(line)
                continue
            base, addrs, names = mod
            a = base + int(m.group(3), 16)
            i = bisect.bisect_right(addrs, a) - 1
            where = f'{names[i]}+0x{a - addrs[i]:x}' if i >= 0 else '?'
            print(f'{m.group(1)}{m.group(2)}+0x{m.group(3)}  {where}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
