#!/usr/bin/env python3
# FR : Ajoute le DBZ Launcher (Qt 6, DEC-093) dans un paquet joueur déjà assemblé (Linux ou Windows).
"""Adds the Qt 6 DBZ Launcher (DEC-093) to an unpacked player package made
by scripts/package_local.sh, run by scripts/package_launcher_qt.sh inside
the Qt build containers of scripts/package_studio.sh.

The launcher goes to the package root, next to the old launcher, because it
finds the engine from its own folder (Toolchain::locate: bin/ps2-game,
include/, toolchain/zig).

  linux:   dbz-launcher, qt.conf, qt-plugins/, the libraries it needs in
           lib/ (except those every desktop Linux has), DBZ-Launcher.sh
  windows: Opendbzdc.exe (DEC-192), its DLLs (PE import tables read recursively),
           platforms/, styles/, imageformats/, tls/

Qt is used under the LGPL v3 and OpenSSL under the Apache 2.0 licence:
their licences go to licenses/."""
import argparse
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import package_studio as ps  # noqa: E402  ldd, pe_imports, LINUX_SYSTEM, WIN_SYSTEM, glibc_max

LAUNCH_SH = """#!/bin/sh
# FR : Lance le DBZ Launcher avec ses bibliothèques (Qt, SDL3, OpenSSL).
here="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$here/dbz-launcher" "$@"
"""

NOTE = """
Opendbzdc (nouveau lanceur, Qt {qt})
------------------------------------
{launch}
Plusieurs versions du jeu (japonaise SLPS-25174, européenne SLES-51233,
américaine SLUS-20591) peuvent être installées côte à côte ; le choix se
fait dans Paramètres > Jeux (DEC-128). L'ancien lanceur reste dans le
paquet.
Qt {qt} (LGPL v3, sources : https://download.qt.io/archive/qt/){ossl} :
licences dans licenses/.
"""

PORTABLE = """Opendbzdc portable : tant que ce fichier est la, les jeux prepares, les
sauvegardes et les reglages restent dans le dossier data\\, a cote.
Supprimez-le pour utiliser %APPDATA%\\dbz-budokai-recomp, comme Lancer.exe.
"""

PORTABLE_NOTE = """
Version portable : rien n'est installé et tout reste dans le dossier data\\
(voir portable.txt)."""


def run(cmd):
    subprocess.run(cmd, check=True)


def licenses(pkg, args):
    d = os.path.join(pkg, "licenses")
    os.makedirs(d, exist_ok=True)
    for f in ("LGPL-3.0-only.txt", "GPL-3.0-only.txt"):
        shutil.copy(os.path.join(args.qt_src, "LICENSES", f), os.path.join(d, "Qt-" + f))
    if args.openssl_license:
        shutil.copy(args.openssl_license, os.path.join(d, "OpenSSL.txt"))


def note(pkg, args, launch):
    with open(os.path.join(pkg, "LISEZMOI.txt"), "a", encoding="utf-8") as f:
        f.write(NOTE.format(qt=args.qt_version, launch=launch, ossl=" et\nOpenSSL (Apache 2.0)" if args.openssl_license else ""))


def assets(pkg, args):
    if args.assets:
        shutil.copytree(args.assets, os.path.join(pkg, "assets"), dirs_exist_ok=True)


def linux(args):
    pkg = args.pkg
    if not os.path.isfile(os.path.join(pkg, "bin", "ps2-game")):
        sys.exit("not a Linux player package: " + pkg)
    exe = os.path.join(pkg, "dbz-launcher")
    shutil.copy(args.exe, exe)
    run(["strip", exe])
    no_build_path(exe)
    with open(os.path.join(pkg, "qt.conf"), "w") as f:
        f.write("[Paths]\nPrefix = .\nPlugins = qt-plugins\n")
    plug = os.path.join(args.qt, "plugins")
    for d in ("platforms", "imageformats"):
        os.makedirs(os.path.join(pkg, "qt-plugins", d), exist_ok=True)
    tls = "tls/libqopensslbackend.so"  # update check (DEC-195); uses the system's OpenSSL 3
    if os.path.isfile(os.path.join(plug, tls)):
        os.makedirs(os.path.join(pkg, "qt-plugins", "tls"), exist_ok=True)
        shutil.copy(os.path.join(plug, tls), os.path.join(pkg, "qt-plugins", tls))
    for p in ("platforms/libqxcb.so", "platforms/libqoffscreen.so", "platforms/libqminimal.so"):
        shutil.copy(os.path.join(plug, p), os.path.join(pkg, "qt-plugins", p))
    for f in sorted(os.listdir(os.path.join(plug, "imageformats"))):
        shutil.copy(os.path.join(plug, "imageformats", f), os.path.join(pkg, "qt-plugins", "imageformats", f))
    env = dict(os.environ, LD_LIBRARY_PATH=":".join([os.path.join(pkg, "lib"), os.path.join(args.qt, "lib")] + args.extra_lib))
    todo = [exe] + [os.path.join(r, f) for r, _, fs in os.walk(os.path.join(pkg, "qt-plugins")) for f in fs]
    copied, seen = [], set(os.listdir(os.path.join(pkg, "lib")))
    while todo:
        b = todo.pop()
        libs, missing = ps.ldd(b, env)
        if missing:
            sys.exit("%s: missing %s" % (b, ", ".join(missing)))
        for soname, path in libs.items():
            if soname in seen or ps.LINUX_SYSTEM.match(soname):
                continue
            seen.add(soname)
            dst = os.path.join(pkg, "lib", soname)
            shutil.copy(os.path.realpath(path), dst)
            os.chmod(dst, 0o755)
            run(["strip", "--strip-unneeded", dst])
            copied.append(soname)
            todo.append(dst)
    with open(os.path.join(pkg, "DBZ-Launcher.sh"), "w") as f:
        f.write(LAUNCH_SH)
    os.chmod(os.path.join(pkg, "DBZ-Launcher.sh"), 0o755)
    assets(pkg, args)
    licenses(pkg, args)
    note(pkg, args, "Lancer : ./DBZ-Launcher.sh")
    bins = [exe] + [os.path.join(r, f) for r, _, fs in os.walk(pkg) for f in fs if ".so" in f]
    print("bundled:", ", ".join(sorted(copied)))
    print("highest glibc symbol needed:", ps.glibc_max(bins))


def no_build_path(exe):
    """DEC-218: the folder of the sources names the developer's account."""
    data = open(exe, "rb").read().lower()
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if not root.startswith(os.path.expanduser("~")):
        return  # a build container: /src names nobody
    for path in {root.lower(), root.lower().replace("\\", "/")}:
        for enc in ("utf-8", "utf-16-le"):
            if path.encode(enc) in data:
                sys.exit("path of the build machine inside " + exe)


def windows(args):
    pkg = args.pkg
    if not os.path.isfile(os.path.join(pkg, "bin", "ps2-game.exe")):
        sys.exit("not a Windows player package: " + pkg)
    exe = os.path.join(pkg, "Opendbzdc.exe")
    shutil.copy(args.exe, exe)
    run([args.strip, "--strip-all", exe])
    no_build_path(exe)
    plug = os.path.join(args.qt, "plugins")
    added = [exe]
    for d, only in (("platforms", "qwindows.dll"), ("imageformats", None), ("styles", None), ("tls", "qschannelbackend.dll")):  # tls: update check (DEC-195)
        src = os.path.join(plug, d)
        if not os.path.isdir(src):
            continue
        os.makedirs(os.path.join(pkg, d), exist_ok=True)
        for f in sorted(os.listdir(src)):
            if f.endswith(".dll") and (only is None or f == only):
                shutil.copy(os.path.join(src, f), os.path.join(pkg, d, f))
                run([args.strip, "--strip-unneeded", os.path.join(pkg, d, f)])
                added.append(os.path.join(pkg, d, f))
    ps.args_objdump = args.objdump
    present = {f.lower() for f in os.listdir(pkg)}
    todo, seen, copied, unknown = list(added), set(), [], set()
    while todo:
        b = todo.pop()
        for dll in ps.pe_imports(b):
            k = dll.lower()
            if k in seen:
                continue
            seen.add(k)
            if ps.WIN_SYSTEM.match(dll) or k in present:
                continue
            src = next((os.path.join(d, f) for d in args.dll_dir if os.path.isdir(d) for f in os.listdir(d) if f.lower() == k), None)
            if not src:
                unknown.add(dll)
                continue
            dst = os.path.join(pkg, os.path.basename(src))
            shutil.copy(src, dst)
            run([args.strip, "--strip-unneeded", dst])
            copied.append(os.path.basename(src))
            todo.append(dst)
    if unknown:
        sys.exit("DLL not found (and not a Windows system DLL): " + ", ".join(sorted(unknown)))
    assets(pkg, args)
    licenses(pkg, args)
    note(pkg, args, "Lancer : Opendbzdc.exe" + (PORTABLE_NOTE if args.portable else ""))
    if args.portable:
        with open(os.path.join(pkg, "portable.txt"), "w", encoding="utf-8", newline="\r\n") as f:
            f.write(PORTABLE)
    print("bundled:", ", ".join(sorted(copied)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("target", choices=("linux", "windows"))
    ap.add_argument("--pkg", required=True, help="unpacked player package folder")
    ap.add_argument("--exe", required=True)
    ap.add_argument("--qt", required=True)
    ap.add_argument("--qt-src", required=True)
    ap.add_argument("--qt-version", required=True)
    ap.add_argument("--openssl-license")
    ap.add_argument("--assets")
    ap.add_argument("--extra-lib", action="append", default=[])
    ap.add_argument("--dll-dir", action="append", default=[])
    ap.add_argument("--portable", action="store_true", help="windows: portable.txt, data kept in the package folder (DEC-192)")
    ap.add_argument("--objdump", default="objdump")
    ap.add_argument("--strip", default="strip")
    args = ap.parse_args()
    (linux if args.target == "linux" else windows)(args)


if __name__ == "__main__":
    main()
