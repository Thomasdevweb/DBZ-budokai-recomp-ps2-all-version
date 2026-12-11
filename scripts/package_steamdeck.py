#!/usr/bin/env python3
"""Assembles the Steam Deck / Linux x86-64 package (DEC-063, DEC-067).

    python3 -I scripts/package_steamdeck.py --build build/ci --out dist [--zig DIR] [--deb] [--rpm]

Package (one folder, also written as <name>.tar.gz):
  Lancer.sh            starts the launcher (bundled libraries first)
  ps2-launcher         ISO choice, recompilation on the machine, start
  bin/                 ps2-game (game host), ps2-recomp, ps2-vurecomp, ps2-extract
  include/runtime/     engine headers the generated C includes
  lib/                 SDL3 (SteamOS does not provide it, ⚠ not checked
                       on every SteamOS version)
  bin/gamecontrollerdb.txt  controller mappings (SDL_GameControllerDB,
                       zlib licence, --pad-db; DEC-069)
  toolchain/zig/       the Zig compiler (--zig: an unpacked official
                       archive), used to compile the game on the Deck
  LISEZMOI.txt
No game data is ever put in the package: the user's ISO is read on the
Deck and everything derived from it stays in the user's data folder.
The highest glibc symbol version the binaries and the bundled libraries
need is printed and written to LISEZMOI.txt (the system's glibc must be at
least that one); a dependency on libstdc++ (GLIBCXX) is printed too (none
when built with PS2_STATIC_CXX_RUNTIME, DEC-067).

--appimage RUNTIME also writes <name>.AppImage (DEC-087): the same folder
as a squashfs image (mksquashfs, zstd) after the AppImage type 2 runtime
(the file RUNTIME, an official static build: no libfuse2 needed, works on
SteamOS and Arch Linux). The data stays in the user's folders, as with the
folder package.
FR : --appimage écrit aussi un fichier .AppImage unique (un seul fichier à
lancer, pour Arch Linux et le Steam Deck).

--deb / --rpm also write <name>.deb / .rpm (dpkg-deb, rpmbuild): the same
folder installed in /opt/dbz-budokai-native, a command
/usr/bin/dbz-budokai-native and a menu entry. They install nothing else:
the libraries are in the folder, nothing is downloaded or installed at
run time.
"""
import argparse
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile

SRC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAME = "DBZ-Budokai-Native-Linux-x86_64"
PKG = "dbz-budokai-native"          # .deb / .rpm name, command, /opt folder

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
~/.local/share/dbz-budokai-recomp/
  (au premier lancement, les sauvegardes et reglages de l'ancien dossier
   ~/.local/share/ps2-native/dbz-budokai/ y sont copies ; l'ancien reste intact)
  save/card0.ps2   carte memoire (tes sauvegardes)
  display.ini      affichage (resolution du jeu, taille, plein ecran, filtre ;
                   menu en jeu : Echap, F1 ou bouton central PS / Xbox / Home)
  gamecontrollerdb.txt  tes propres correspondances de manettes (facultatif)
  game/            jeu compile pour ta machine
  build.log, game.log  journaux

Limites connues (honnetete technique)
-------------------------------------
- Teste sur PC Linux. Pas encore teste sur un vrai Steam Deck.
- Il faut un GPU Vulkan (le Deck en a un).
- glibc minimale requise : {glibc}

Paquets .deb / .rpm
-------------------
Installe le meme dossier dans /opt/dbz-budokai-native ; commande
"dbz-budokai-native" et entree "Dragon Ball Z Budokai (natif)" dans le menu.
Toutes les bibliotheques necessaires (SDL3, libstdc++) sont dans le dossier :
rien d'autre a installer, sauf un pilote Vulkan (sans Vulkan, le jeu passe
au rendu CPU, plus lent).
"""

DESKTOP = """[Desktop Entry]
Type=Application
Name=Dragon Ball Z Budokai (natif)
Comment=Moteur natif PS2 : recompile ton ISO pour cette machine
Exec=dbz-budokai-native
Icon=applications-games
Terminal=false
Categories=Game;
"""

WRAPPER = "#!/bin/sh\nexec /opt/dbz-budokai-native/Lancer.sh \"$@\"\n"

APPRUN = """#!/bin/sh
# AppImage entry (DEC-087): the launcher with the bundled libraries first
here="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$here/ps2-launcher" "$@"
"""


def icon_png(size=256):
    """An original, generic icon (no game artwork): an orange disc with a
    light ring on a dark blue square, as an 8-bit RGBA PNG (stdlib only)"""
    import struct
    import zlib
    rows = []
    c = (size - 1) / 2.0
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            d = ((x - c) ** 2 + (y - c) ** 2) ** 0.5 / (size / 2.0)
            if d < 0.62:
                px = (245, 140, 30, 255)
            elif d < 0.70:
                px = (250, 245, 235, 255)
            else:
                px = (22, 32, 64, 255)
            row += bytes(px)
        rows.append(bytes(row))
    raw = zlib.compress(b"".join(rows), 9)

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", raw) + chunk(b"IEND", b""))


def write_appimage(pkg, out, runtime):
    """<out>/NAME.AppImage: AppImage type 2 runtime + squashfs of the folder"""
    with tempfile.TemporaryDirectory(dir=out) as top:
        appdir = os.path.join(top, "AppDir")
        shutil.copytree(pkg, appdir, symlinks=True)
        with open(os.path.join(appdir, "AppRun"), "w", encoding="utf-8") as f:
            f.write(APPRUN)
        os.chmod(os.path.join(appdir, "AppRun"), 0o755)
        with open(os.path.join(appdir, PKG + ".desktop"), "w", encoding="utf-8") as f:
            f.write(DESKTOP.replace("Exec=" + PKG, "Exec=AppRun").replace("Icon=applications-games", "Icon=" + PKG))
        with open(os.path.join(appdir, PKG + ".png"), "wb") as f:
            f.write(icon_png())
        os.symlink(PKG + ".png", os.path.join(appdir, ".DirIcon"))
        sq = os.path.join(top, "image.squashfs")
        run(["mksquashfs", appdir, sq, "-root-owned", "-noappend", "-comp", "zstd", "-quiet"])
        img = os.path.join(out, NAME + ".AppImage")
        with open(img, "wb") as o:
            for part in (runtime, sq):
                with open(part, "rb") as i:
                    shutil.copyfileobj(i, o)
        os.chmod(img, 0o755)
    return img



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


def max_version(paths, tag):
    """highest TAG_x.y[.z] symbol version needed by the ELF files (\"\" if none)"""
    best = ()
    for p in paths:
        out = subprocess.run(["objdump", "-T", p], capture_output=True, text=True).stdout
        for v in re.findall(tag + r"_(\d+(?:\.\d+)+)", out):
            best = max(best, tuple(int(x) for x in v.split(".")))
    return ".".join(str(x) for x in best)


def max_glibc(paths):
    return max_version(paths, "GLIBC") or "0.0"


def tree_files(root):
    for d, _, fs in os.walk(root):
        for f in fs:
            yield os.path.join(d, f)


def write_deb(pkg, out, version, glibc):
    """<out>/PKG.deb: the folder in /opt/PKG, /usr/bin/PKG, a menu entry"""
    with tempfile.TemporaryDirectory(dir=out) as root:
        shutil.copytree(pkg, os.path.join(root, "opt", PKG), symlinks=True)
        os.makedirs(os.path.join(root, "usr", "bin"))
        w = os.path.join(root, "usr", "bin", PKG)
        with open(w, "w", encoding="utf-8") as f:
            f.write(WRAPPER)
        os.chmod(w, 0o755)
        os.makedirs(os.path.join(root, "usr", "share", "applications"))
        with open(os.path.join(root, "usr", "share", "applications", PKG + ".desktop"), "w", encoding="utf-8") as f:
            f.write(DESKTOP)
        os.makedirs(os.path.join(root, "DEBIAN"))
        for d, _, _ in os.walk(root):
            os.chmod(d, 0o755)
        size = sum(os.path.getsize(f) for f in tree_files(root)) // 1024
        with open(os.path.join(root, "DEBIAN", "control"), "w", encoding="utf-8") as f:
            f.write(f"Package: {PKG}\nVersion: {version}\nArchitecture: amd64\nMaintainer: DBZ native engine <noreply@invalid>\n"
                    f"Installed-Size: {size}\nDepends: libc6 (>= {glibc})\nRecommends: libvulkan1\nSection: games\nPriority: optional\n"
                    "Description: native PS2 reconstruction engine for Dragon Ball Z Budokai\n"
                    " Recompiles the user's own ISO into native code on this machine.\n"
                    " No game data is included.\n")
        deb = os.path.join(out, PKG + ".deb")
        run(["dpkg-deb", "--root-owner-group", "--build", root, deb])
    return deb


def write_rpm(pkg, out, version, glibc):
    """<out>/PKG.rpm with the same layout as the .deb (rpmbuild)"""
    with tempfile.TemporaryDirectory(dir=out) as top:
        for d in ("BUILD", "RPMS", "SOURCES", "SPECS", "SRPMS", "BUILDROOT"):
            os.makedirs(os.path.join(top, d))
        spec = os.path.join(top, "SPECS", PKG + ".spec")
        rpmver = re.sub(r"[^A-Za-z0-9._+~]", ".", version)
        with open(spec, "w", encoding="utf-8") as f:
            f.write(f"""Name: {PKG}
Version: {rpmver}
Release: 1
Summary: Native PS2 reconstruction engine for Dragon Ball Z Budokai
License: see the project
BuildArch: x86_64
AutoReqProv: no
Requires: glibc >= {glibc}
%description
Recompiles the user's own ISO into native code on this machine. No game data is included.
%define __strip /bin/true
%define debug_package %{{nil}}
%define _build_id_links none
%install
mkdir -p %{{buildroot}}/opt %{{buildroot}}/usr/bin %{{buildroot}}/usr/share/applications
cp -a "{pkg}" %{{buildroot}}/opt/{PKG}
printf '{WRAPPER.replace(chr(10), chr(92) + "n")}' > %{{buildroot}}/usr/bin/{PKG}
chmod 755 %{{buildroot}}/usr/bin/{PKG}
cat > %{{buildroot}}/usr/share/applications/{PKG}.desktop <<'DESKTOP_EOF'
{DESKTOP}DESKTOP_EOF
%files
/opt/{PKG}
/usr/bin/{PKG}
/usr/share/applications/{PKG}.desktop
""")
        run(["rpmbuild", "--define", f"_topdir {top}", "-bb", spec])
        built = [p for p in tree_files(os.path.join(top, "RPMS")) if p.endswith(".rpm")]
        if len(built) != 1:
            raise SystemExit(f"rpmbuild produced {built}")
        rpm = os.path.join(out, PKG + ".rpm")
        shutil.move(built[0], rpm)
    return rpm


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
    ap.add_argument("--build", required=True, help="CMake build directory (Release)")
    ap.add_argument("--out", required=True, help="output folder")
    ap.add_argument("--zig", help="unpacked Zig folder (holds the zig executable and lib/)")
    ap.add_argument("--pad-db", help="folder with gamecontrollerdb.txt and its licence (put in bin/)")
    ap.add_argument("--deb", action="store_true", help="also write a .deb")
    ap.add_argument("--rpm", action="store_true", help="also write a .rpm")
    ap.add_argument("--appimage", metavar="RUNTIME", help="also write a .AppImage with this AppImage type 2 runtime file")
    ap.add_argument("--version", default="0.0.0", help="package version (.deb / .rpm)")
    a = ap.parse_args()
    b = os.path.abspath(a.build)
    out = os.path.abspath(a.out)
    pkg = os.path.join(out, NAME)
    if os.path.exists(pkg):
        print(f"{pkg} exists already: choose another --out")
        return 2
    exes = {"ps2-launcher": pkg, "ps2-game": os.path.join(pkg, "bin"), "ps2-recomp": os.path.join(pkg, "bin"),
            "ps2-vurecomp": os.path.join(pkg, "bin"), "ps2-extract": os.path.join(pkg, "bin")}  # DEC-140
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
    if a.pad_db and not copy_pad_db(os.path.abspath(a.pad_db), os.path.join(pkg, "bin")):
        return 2
    launch = os.path.join(pkg, "Lancer.sh")
    with open(launch, "w", encoding="utf-8") as f:
        f.write('#!/bin/sh\n# Starts the launcher with the bundled libraries (DEC-063).\n'
                'here="$(cd "$(dirname "$0")" && pwd)"\n'
                'export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"\n'
                'exec "$here/ps2-launcher" "$@"\n')
    os.chmod(launch, os.stat(launch).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    elfs = [os.path.join(d, e) for e, d in exes.items()] + [os.path.join(pkg, "lib", k) for k in sdl]
    glibc = max_glibc(elfs)
    glibcxx = max_version(elfs, "GLIBCXX")
    with open(os.path.join(pkg, "LISEZMOI.txt"), "w", encoding="utf-8") as f:
        f.write(README.format(glibc=glibc))
    tgz = os.path.join(out, NAME + ".tar.gz")
    with tarfile.open(tgz, "w:gz") as t:
        t.add(pkg, arcname=NAME)
    print(f"package: {pkg}\narchive: {tgz} ({os.path.getsize(tgz) / 1e6:.1f} MB)\nbundled: {', '.join(sdl) or 'none'}"
          f"{', zig' if a.zig else ''}{', controller database' if a.pad_db else ''}\nhighest glibc symbol needed: {glibc}\n"
          f"libstdc++ needed: {'GLIBCXX ' + glibcxx if glibcxx else 'no (linked in)'}")
    if a.deb:
        print("deb:", write_deb(pkg, out, a.version, glibc))
    if a.rpm:
        print("rpm:", write_rpm(pkg, out, a.version, glibc))
    if a.appimage:
        print("appimage:", write_appimage(pkg, out, os.path.abspath(a.appimage)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
