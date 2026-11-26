#!/usr/bin/env python3
"""Assembles the Steam Deck / Linux x86-64 package (DEC-063).

    python3 -I scripts/package_steamdeck.py --build build/ci --out dist [--zig DIR]

Package (one folder, also written as <name>.tar.gz):
  Lancer.sh            starts the launcher (bundled libraries first)
  ps2-launcher         ISO choice, recompilation on the machine, start
  bin/                 ps2-game (game host), ps2-recomp, ps2-vurecomp
  include/runtime/     engine headers the generated C includes
  lib/                 SDL3 (SteamOS does not provide it, ⚠ not checked
                       on every SteamOS version)
  toolchain/zig/       the Zig compiler (--zig: an unpacked official
                       archive), used to compile the game on the Deck
  LISEZMOI.txt
No game data is ever put in the package: the user's ISO is read on the
Deck and everything derived from it stays in the user's data folder.
The highest glibc symbol version the binaries need is printed and written
to LISEZMOI.txt (the Deck's glibc must be at least that one).
"""
import argparse
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile

SRC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAME = "DBZ-Budokai-Native-Linux-x86_64"

README = """Dragon Ball Z Budokai - moteur natif PS2 (Steam Deck / Linux x86-64)
====================================================================

Le jeu n'est PAS fourni. Il te faut ta propre ISO de Dragon Ball Z Budokai
(version japonaise, SLPS-25174).

Rien n'est emule : au premier lancement, le code du jeu est lu dans ton ISO,
traduit en C puis compile pour ta machine (1 a 5 minutes, une seule fois),
avec le compilateur Zig fourni dans toolchain/.

Steam Deck
----------
1. Mode Bureau : extrais ce dossier ou tu veux (par exemple ~/Jeux).
2. Dans Steam : Jeux > Ajouter un jeu non-Steam > Parcourir > Lancer.sh.
3. Retour au Mode Jeu, lance-le depuis ta bibliotheque.
4. Choisis l'ISO avec la croix directionnelle (A : ouvrir, B : dossier
   parent, Y : emplacements dont la carte SD /run/media), puis "Jouer".

Linux (PC)
----------
./Lancer.sh  (ou ./Lancer.sh --iso "/chemin/vers/le/jeu.iso")

Donnees
-------
~/.local/share/ps2-native/dbz-budokai/
  save/card0.ps2   carte memoire (tes sauvegardes)
  display.ini      affichage (taille, plein ecran, filtre)
  game/            jeu compile pour ta machine
  build.log, game.log  journaux

Limites connues (honnetete technique)
-------------------------------------
- Teste sur PC Linux. Pas encore teste sur un vrai Steam Deck.
- Il faut un GPU Vulkan (le Deck en a un).
- glibc minimale requise : {glibc}
"""


def run(cmd, **kw):
    print("+", " ".join(cmd), flush=True)
    return subprocess.run(cmd, check=True, **kw)


def needed_libs(binary):
    out = subprocess.run(["ldd", binary], capture_output=True, text=True, check=True).stdout
    libs = {}
    for line in out.splitlines():
        m = re.match(r"\s*(\S+) => (\S+)", line)
        if m:
            libs[m.group(1)] = m.group(2)
    return libs


def max_glibc(paths):
    best = (0, 0)
    for p in paths:
        out = subprocess.run(["objdump", "-T", p], capture_output=True, text=True).stdout
        for v in re.findall(r"GLIBC_(\d+)\.(\d+)", out):
            best = max(best, (int(v[0]), int(v[1])))
    return f"{best[0]}.{best[1]}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", required=True, help="CMake build directory (Release)")
    ap.add_argument("--out", required=True, help="output folder")
    ap.add_argument("--zig", help="unpacked Zig folder (holds the zig executable and lib/)")
    a = ap.parse_args()
    b = os.path.abspath(a.build)
    out = os.path.abspath(a.out)
    pkg = os.path.join(out, NAME)
    if os.path.exists(pkg):
        print(f"{pkg} exists already: choose another --out")
        return 2
    exes = {"ps2-launcher": pkg, "ps2-game": os.path.join(pkg, "bin"), "ps2-recomp": os.path.join(pkg, "bin"),
            "ps2-vurecomp": os.path.join(pkg, "bin")}
    for e, d in exes.items():
        if not os.path.isfile(os.path.join(b, e)):
            print(f"missing {e} in {b}: build the Release first (SDL3 and Vulkan needed)")
            return 2
    for d in (pkg, os.path.join(pkg, "bin"), os.path.join(pkg, "lib"), os.path.join(pkg, "include", "runtime")):
        os.makedirs(d)
    for e, d in exes.items():
        shutil.copy2(os.path.join(b, e), os.path.join(d, e))
        run(["strip", os.path.join(d, e)]) if e != "ps2-game" else run(["strip", "--strip-debug", os.path.join(d, e)])
    for h in sorted(os.listdir(os.path.join(SRC, "engine", "runtime"))):
        if h.endswith(".h"):
            shutil.copy2(os.path.join(SRC, "engine", "runtime", h), os.path.join(pkg, "include", "runtime", h))
    # SDL3 only: the Vulkan loader, libc, libstdc++ and the drivers come from the system
    libs = {}
    for e in ("ps2-launcher", "ps2-game"):
        libs.update(needed_libs(os.path.join(b, e)))
    sdl = [k for k in libs if k.startswith("libSDL3.so")]
    for k in sdl:
        shutil.copy2(os.path.realpath(libs[k]), os.path.join(pkg, "lib", k))
    if a.zig:
        z = os.path.abspath(a.zig)
        if not os.path.isfile(os.path.join(z, "zig")):
            print(f"no zig executable in {z}")
            return 2
        shutil.copytree(z, os.path.join(pkg, "toolchain", "zig"), symlinks=True)
    launch = os.path.join(pkg, "Lancer.sh")
    with open(launch, "w", encoding="utf-8") as f:
        f.write('#!/bin/sh\n# Starts the launcher with the bundled libraries (DEC-063).\n'
                'here="$(cd "$(dirname "$0")" && pwd)"\n'
                'export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"\n'
                'exec "$here/ps2-launcher" "$@"\n')
    os.chmod(launch, os.stat(launch).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    glibc = max_glibc([os.path.join(d, e) for e, d in exes.items()])
    with open(os.path.join(pkg, "LISEZMOI.txt"), "w", encoding="utf-8") as f:
        f.write(README.format(glibc=glibc))
    tgz = os.path.join(out, NAME + ".tar.gz")
    with tarfile.open(tgz, "w:gz") as t:
        t.add(pkg, arcname=NAME)
    print(f"package: {pkg}\narchive: {tgz} ({os.path.getsize(tgz) / 1e6:.1f} MB)\nbundled: {', '.join(sdl) or 'none'}"
          f"{', zig' if a.zig else ''}\nhighest glibc symbol needed: {glibc}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
