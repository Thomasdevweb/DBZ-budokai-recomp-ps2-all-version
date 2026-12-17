#!/usr/bin/env python3
# FR : Résume les lignes « runner: live period » d'un journal du jeu sur une plage de VBLANK (banc de combat).
"""live_periods.py: the game's 10-second report lines of a log, summed over
a VBLANK range.

usage: tools/profile/live_periods.py LOG [--from V] [--to V]

LOG: the game's log (scripts/bench_game.ps1 writes <name>.log). A period is
kept when its end VBLANK is in (from, to]. Prints each period's images per
second, late images and stalls, then the lowest and mean images per second
and the sums. The fight of scripts/bench_game.ps1 -Fight: --from 6000 --to 10200.
"""
import argparse
import re
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--from", dest="first", type=int, default=0)
    ap.add_argument("--to", dest="last", type=int, default=1 << 62)
    a = ap.parse_args()
    line_re = re.compile(r"runner: live period vblank=(\d+) .*?\bfps=([\d.]+).*?\blate=(\d+) stalls=(\d+)")
    rows = []
    with open(a.log, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = line_re.search(line)
            if m and a.first < int(m.group(1)) <= a.last:
                rows.append((int(m.group(1)), float(m.group(2)), int(m.group(3)), int(m.group(4))))
    if not rows:
        print("no period in range")
        return 1
    for v, fps, late, stalls in rows:
        print(f"vblank {v:6d}  fps {fps:5.1f}  late {late:4d}  stalls {stalls:4d}")
    fps = [r[1] for r in rows]
    print(f"periods={len(rows)} fps_min={min(fps):.1f} fps_mean={sum(fps) / len(fps):.2f} "
          f"late={sum(r[2] for r in rows)} stalls={sum(r[3] for r in rows)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
