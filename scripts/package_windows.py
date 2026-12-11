#!/usr/bin/env python3
# FR : Fabrique le paquet Windows (.zip avec Lancer.exe).
"""Assembles the Windows x86-64 package (DEC-068), in an MSYS2 shell.

    python -I scripts/package_windows.py --build build/win --out dist --zig DIR

Package (one folder, also written as <name>.zip):
  Lancer.exe           the launcher: double-click it (ISO choice,
                       recompilation on the machine, start)
  *.dll                the libraries the launcher needs (SDL3, ...)
  bin/                 ps2-game.exe (game host), ps2-recomp.exe,
                       ps2-vurecomp.exe, ps2-extract.exe, ps2-game.dll.a (import library the
                       game DLL is linked against) and their libraries
  include/runtime/     engine headers the generated C includes
  bin/gamecontrollerdb.txt  controller mappings (SDL_GameControllerDB,
                       zlib licence, --pad-db; DEC-069)
  toolchain/zig/       the Zig compiler (--zig: an unpacked official
                       archive) that compiles the game on the machine
  LISEZMOI.txt
Only the programs a player needs are put in: no test program. The
libraries are found with objdump (DLL Name) and copied from the MSYS2
prefix, recursively; the system's DLLs (KERNEL32, the Universal C runtime,
...) stay out. The Vulkan loader (vulkan-1.dll) is bundled so that the game
starts even without a Vulkan driver (it then draws with the CPU renderer);
the GPU driver itself comes from the system.
No game data is ever put in the package.
"""
import argparse
import os
import shutil
import subprocess
import sys
import zipfile

SRC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAME = "DBZ-Budokai-Native-Windows-x86_64"

README = """Dragon Ball Z Budokai - moteur natif PS2 (Windows 10 / 11, x86-64)
===================================================================

Le jeu n'est PAS fourni. Il te faut ta propre ISO de Dragon Ball Z Budokai
(version japonaise, SLPS-25174).

Rien n'est emule : au premier lancement, le code du jeu est lu dans ton ISO,
traduit en C puis compile pour ta machine (1 a 5 minutes, une seule fois),
avec le compilateur Zig fourni dans toolchain\\.

Utilisation
-----------
1. Extrais ce dossier ou tu veux (par exemple C:\\Jeux).
2. Double-clique sur Lancer.exe.
3. Choisis l'ISO : manette (croix directionnelle, A ouvrir, B dossier
   parent, Y lecteurs C: D: ..., X fenetre de choix Windows) ou clavier
   (fleches, Entree, Retour arriere, Tab lecteurs, O fenetre de choix),
   puis "Jouer".
Rien a installer : toutes les bibliotheques sont dans le dossier.

Au premier "Jouer" (et a "Recompiler" si l'ISO a change), le contenu de
l'ISO est aussi extrait dans game_files\\ a cote de Lancer.exe (environ
1,4 Go : fichiers AFS du jeu dans game_files\\USR\\, modules, executable),
verifie secteur par secteur, puis lu par le jeu a la place de l'ISO.
Si ce dossier est supprime, il est refait au "Jouer" suivant.

Donnees
-------
%APPDATA%\\dbz-budokai-recomp\\
  (au premier lancement, les sauvegardes et reglages de l'ancien dossier
   %APPDATA%\\ps2-native\\dbz-budokai\\ y sont copies ; l'ancien reste intact)
  save\\card0.ps2   carte memoire (tes sauvegardes)
  display.ini      affichage (resolution du jeu, taille, plein ecran, filtre ;
                   menu en jeu : Echap, F1 ou bouton central PS / Xbox / Home)
  gamecontrollerdb.txt  tes propres correspondances de manettes (facultatif)
  game\\            jeu compile pour ta machine
  build.log, game.log  journaux

Limites connues (honnetete technique)
-------------------------------------
- Windows 10 version 1903 ou plus recent (chemins avec accents en UTF-8).
- Il faut un GPU Vulkan 1.3 a jour ; sans Vulkan, le jeu passe au rendu
  CPU (plus lent).
- Construit et verifie automatiquement (compilation + chargement d'une
  bibliotheque de test) ; le jeu complet a ete lance par un joueur sur un PC
  Windows, sans mesure detaillee.
"""

CROSS_NOTE = """- Ce paquet-ci a ete construit sous Linux (compilation croisee llvm-mingw,
  DEC-083) et n'a pas ete lance sous Windows avant sa publication : en cas
  de probleme, joindre build.log et game.log.
"""

SYSTEM_DLLS_PREFIXES = ("api-ms-win-", "ext-ms-")


def run(cmd, **kw):
    print("+", " ".join(cmd), flush=True)
    return subprocess.run(cmd, check=True, **kw)


def dll_names(binary):
    out = subprocess.run(["objdump", "-p", binary], capture_output=True, text=True, check=True).stdout
    return [line.split("DLL Name:", 1)[1].strip() for line in out.splitlines() if "DLL Name:" in line]


def bundle(binaries, prefix_bin, dest, found):
    """copies into dest the DLLs of `binaries` that live in prefix_bin
    (recursively); the others are the system's. Returns their names."""
    todo = list(binaries)
    copied = []
    while todo:
        b = todo.pop()
        for n in dll_names(b):
            low = n.lower()
            if low in found or low.startswith(SYSTEM_DLLS_PREFIXES):
                continue
            found.add(low)
            src = os.path.join(prefix_bin, n)
            if not os.path.isfile(src):
                continue  # system DLL (KERNEL32.dll, ucrtbase.dll, ...)
            shutil.copy2(src, os.path.join(dest, n))
            copied.append(n)
            todo.append(src)
    return copied


PAD_DB = ("gamecontrollerdb.txt", "gamecontrollerdb.LICENSE.txt")


def copy_pad_db(src, dest):
    """DEC-069: the SDL_GameControllerDB file and its licence, into dest"""
    for n in PAD_DB:
        if not os.path.isfile(os.path.join(src, n)):
            print(f"missing {n} in {src}")
            return False
        shutil.copy2(os.path.join(src, n), os.path.join(dest, n))
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", required=True, help="CMake build directory (Release, MSYS2 UCRT64)")
    ap.add_argument("--out", required=True, help="output folder")
    ap.add_argument("--zig", help="unpacked Zig folder (holds zig.exe and lib/)")
    ap.add_argument("--pad-db", help="folder with gamecontrollerdb.txt and its licence (put in bin/)")
    ap.add_argument("--prefix-bin", help="MSYS2 prefix bin folder (default: the one of objdump)")
    ap.add_argument("--cross", action="store_true",
                    help="built on Linux with llvm-mingw (DEC-083): says so in LISEZMOI.txt (never run on Windows)")
    a = ap.parse_args()
    b = os.path.abspath(a.build)
    out = os.path.abspath(a.out)
    pkg = os.path.join(out, NAME)
    if os.path.exists(pkg):
        print(f"{pkg} exists already: choose another --out")
        return 2
    prefix_bin = a.prefix_bin or os.path.dirname(shutil.which("objdump") or "")
    if not os.path.isdir(prefix_bin):
        print("objdump not found: run in an MSYS2 shell or give --prefix-bin")
        return 2
    binb = os.path.join(pkg, "bin")
    files = {"ps2-launcher.exe": os.path.join(pkg, "Lancer.exe"), "ps2-game.exe": os.path.join(binb, "ps2-game.exe"),
             "ps2-recomp.exe": os.path.join(binb, "ps2-recomp.exe"),
             "ps2-vurecomp.exe": os.path.join(binb, "ps2-vurecomp.exe"),
             "ps2-extract.exe": os.path.join(binb, "ps2-extract.exe"),  # DEC-140
             "ps2-game.dll.a": os.path.join(binb, "ps2-game.dll.a")}
    for f in files:
        if not os.path.isfile(os.path.join(b, f)):
            print(f"missing {f} in {b}: build the Release first (SDL3 and Vulkan needed)")
            return 2
    for d in (pkg, binb, os.path.join(pkg, "include", "runtime")):
        os.makedirs(d)
    for f, dst in files.items():
        shutil.copy2(os.path.join(b, f), dst)
        if f.endswith(".exe"):
            # ps2-game keeps its symbol table: game.dll imports from it by name
            run(["strip", "--strip-debug" if f == "ps2-game.exe" else "--strip-all", dst])
    for h in sorted(os.listdir(os.path.join(SRC, "engine", "runtime"))):
        if h.endswith(".h"):
            shutil.copy2(os.path.join(SRC, "engine", "runtime", h), os.path.join(pkg, "include", "runtime", h))
    top = bundle([files["ps2-launcher.exe"]], prefix_bin, pkg, set())
    tools = bundle([files[f] for f in ("ps2-game.exe", "ps2-recomp.exe", "ps2-vurecomp.exe", "ps2-extract.exe")], prefix_bin, binb, set())
    if a.zig:
        z = os.path.abspath(a.zig)
        if not os.path.isfile(os.path.join(z, "zig.exe")):
            print(f"no zig.exe in {z}")
            return 2
        shutil.copytree(z, os.path.join(pkg, "toolchain", "zig"))
    if a.pad_db and not copy_pad_db(os.path.abspath(a.pad_db), os.path.join(pkg, "bin")):
        return 2
    with open(os.path.join(pkg, "LISEZMOI.txt"), "w", encoding="utf-8", newline="\r\n") as f:
        f.write(README)
        if a.cross:
            f.write(CROSS_NOTE)
    archive = os.path.join(out, NAME + ".zip")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for root, _, names in os.walk(pkg):
            for n in sorted(names):
                p = os.path.join(root, n)
                z.write(p, os.path.join(NAME, os.path.relpath(p, pkg)))
    exes = sorted(os.path.relpath(os.path.join(r, n), pkg) for r, _, ns in os.walk(pkg) for n in ns
                  if n.endswith(".exe") and "toolchain" not in r)
    print(f"package: {pkg}\narchive: {archive} ({os.path.getsize(archive) / 1e6:.1f} MB)\n"
          f"programs: {', '.join(exes)}\nlibraries next to Lancer.exe: {', '.join(sorted(top)) or 'none'}\n"
          f"libraries in bin: {', '.join(sorted(tools)) or 'none'}{chr(10) + 'zig: bundled' if a.zig else ''}"
          f"{chr(10) + 'controller database: bundled' if a.pad_db else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
