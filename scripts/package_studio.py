#!/usr/bin/env python3
# FR : Assemble les paquets de DBZ Studio (Linux : dossier, .tar.gz, AppImage ; Windows : .zip) avec Qt et SDL3 (DEC-103).
"""DBZ Studio player packages (DEC-103), run by scripts/package_studio.sh
inside its build containers.

  linux:   <out>/DBZ-Studio-<ver>-Linux-x86_64/ (dbz-studio.sh, bin/, lib/,
           plugins/), its .tar.gz and an AppImage (type 2 runtime + zstd
           squashfs, as scripts/package_steamdeck.py). The libraries the
           program needs are copied, except those every desktop Linux has
           (glibc, libstdc++, X11 / xcb core, fontconfig, freetype, zlib...).
  windows: <out>/DBZ-Studio-<ver>-Windows-x86_64/ (dbz-studio.exe, Qt and
           SDL3 DLLs, libc++ of llvm-mingw, platforms/, imageformats/) and
           its .zip. The DLLs are found by reading the PE import tables
           (objdump -p), recursively, in the folders given.

Qt is used under the LGPL v3: its license and where its source comes from
are written into the package (LISEZMOI.txt, licenses/)."""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from package_steamdeck import icon_png  # noqa: E402  the project's own generic icon

# libraries every desktop Linux provides (and that must come from the system)
LINUX_SYSTEM = re.compile(
    r"^(ld-linux.*|libc|libm|libdl|libpthread|librt|libresolv|libutil|libanl|libstdc\+\+|libgcc_s|"
    r"libX11|libX11-xcb|libxcb|libXau|libXdmcp|libXext|libXrender|libfontconfig|libfreetype|libexpat|libz|"
    r"libpng16|libbrotli.*|libbz2|libuuid|libGL.*|libEGL|libOpenGL|libglib-2\.0|libgthread-2\.0|libpcre|"
    r"libdbus-1|libsystemd|liblzma|libzstd|liblz4|libgcrypt|libgpg-error|libcap)\.so")

README = """DBZ Studio {ver} — outil de mods pour Dragon Ball Z Budokai recompilé (SLPS-25174)

Explorer le disque du jeu (votre ISO, jamais modifiée), extraire les textures
en PNG et les modèles 3D, agrandir les textures (HD, Full HD, 4K, 8K) en mod,
créer et activer des mods (mod.json). Les mods sont lus par le jeu au
démarrage (DEC-101). Les mods vont dans le dossier des données du jeu :
  Linux : ~/.local/share/dbz-budokai-recomp/mods/
  Windows : %APPDATA%\\dbz-budokai-recomp\\mods\\

{launch}

Pas encore fait : conversion des modèles 3D (OBJ, glTF, FBX), activation des
mods depuis les options du jeu.

Logiciels inclus :
- Qt {qt} (qtbase, qtimageformats), licence LGPL v3 (licenses/), sources :
  https://download.qt.io/archive/qt/{qtmm}/{qt}/submodules/ ; compilé sans
  modification. Vous pouvez remplacer les bibliothèques Qt par les vôtres.
- SDL {sdl}, licence zlib (licenses/SDL.txt).
"""


def run(cmd, **kw):
    print("+", " ".join(cmd), flush=True)
    return subprocess.run(cmd, check=True, **kw)


def ldd(path, env):
    out = subprocess.run(["ldd", path], capture_output=True, text=True, check=True, env=env).stdout
    libs, missing = {}, []
    for line in out.splitlines():
        m = re.match(r"\s*(\S+) => (\S+)", line)
        if m and m.group(2) == "not":
            missing.append(m.group(1))
        elif m:
            libs[m.group(1)] = m.group(2)
    return libs, missing


def glibc_max(paths):
    best = (0, 0)
    for p in paths:
        out = subprocess.run(["objdump", "-T", p], capture_output=True, text=True).stdout
        for a, b in re.findall(r"GLIBC_(\d+)\.(\d+)", out):
            best = max(best, (int(a), int(b)))
    return "%d.%d" % best


def licenses(pkg, args):
    d = os.path.join(pkg, "licenses")
    os.makedirs(d, exist_ok=True)
    shutil.copy(os.path.join(args.qt_src, "LICENSES", "LGPL-3.0-only.txt"), os.path.join(d, "Qt-LGPL-3.0-only.txt"))
    shutil.copy(os.path.join(args.qt_src, "LICENSES", "GPL-3.0-only.txt"), os.path.join(d, "Qt-GPL-3.0-only.txt"))
    shutil.copy(args.sdl_license, os.path.join(d, "SDL.txt"))


def readme(pkg, args, launch):
    qtmm = ".".join(args.qt_version.split(".")[:2])
    with open(os.path.join(pkg, "LISEZMOI.txt"), "w", encoding="utf-8") as f:
        f.write(README.format(ver=args.version, launch=launch, qt=args.qt_version, qtmm=qtmm, sdl=args.sdl_version))


APPRUN = """#!/bin/sh
# FR : Lance DBZ Studio avec ses bibliothèques (Qt, SDL3).
here="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$here/bin/dbz-studio" "$@"
"""

DESKTOP = """[Desktop Entry]
Type=Application
Name=DBZ Studio
Comment=Mods pour Dragon Ball Z Budokai recompilé
Exec=AppRun
Icon=dbz-studio
Categories=Utility;Development;
Terminal=false
"""


def linux(args):
    name = "DBZ-Studio-%s-Linux-x86_64" % args.version
    pkg = os.path.join(args.out, name)
    shutil.rmtree(pkg, ignore_errors=True)
    for d in ("bin", "lib", "plugins/platforms", "plugins/imageformats"):
        os.makedirs(os.path.join(pkg, d))
    shutil.copy(args.exe, os.path.join(pkg, "bin", "dbz-studio"))
    run(["strip", os.path.join(pkg, "bin", "dbz-studio")])
    with open(os.path.join(pkg, "bin", "qt.conf"), "w") as f:
        f.write("[Paths]\nPrefix = ..\nPlugins = plugins\n")
    plug = os.path.join(args.qt, "plugins")
    for p in ("platforms/libqxcb.so", "platforms/libqoffscreen.so", "platforms/libqminimal.so"):
        shutil.copy(os.path.join(plug, p), os.path.join(pkg, "plugins", p))
    for f in sorted(os.listdir(os.path.join(plug, "imageformats"))):
        shutil.copy(os.path.join(plug, "imageformats", f), os.path.join(pkg, "plugins", "imageformats", f))
    # every library the program and its plugins need, except the system's
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(args.qt, "lib") + ":" + args.extra_lib)
    todo = [os.path.join(pkg, "bin", "dbz-studio")] + [
        os.path.join(r, f) for r, _, fs in os.walk(os.path.join(pkg, "plugins")) for f in fs]
    copied, seen = [], set()
    while todo:
        b = todo.pop()
        libs, missing = ldd(b, env)
        if missing:
            sys.exit("%s: missing %s" % (b, ", ".join(missing)))
        for soname, path in libs.items():
            if soname in seen or LINUX_SYSTEM.match(soname):
                continue
            seen.add(soname)
            dst = os.path.join(pkg, "lib", soname)
            shutil.copy(os.path.realpath(path), dst)
            os.chmod(dst, 0o755)
            run(["strip", "--strip-unneeded", dst])
            copied.append(soname)
            todo.append(dst)
    licenses(pkg, args)
    readme(pkg, args, "Lancer : ./dbz-studio.sh (ou l'AppImage).")
    with open(os.path.join(pkg, "dbz-studio.sh"), "w") as f:
        f.write(APPRUN)
    os.chmod(os.path.join(pkg, "dbz-studio.sh"), 0o755)
    binaries = [os.path.join(r, f) for r, _, fs in os.walk(pkg) for f in fs if f.endswith(".so") or ".so." in f or f == "dbz-studio"]
    print("bundled:", ", ".join(sorted(copied)))
    print("highest glibc symbol needed:", glibc_max(binaries))
    tgz = os.path.join(args.out, name + ".tar.gz")
    with tarfile.open(tgz, "w:gz") as t:
        t.add(pkg, arcname=name)
    print("archive:", tgz)
    # AppImage
    with tempfile.TemporaryDirectory(dir=args.out) as top:
        appdir = os.path.join(top, "AppDir")
        shutil.copytree(pkg, appdir, symlinks=True)
        os.rename(os.path.join(appdir, "dbz-studio.sh"), os.path.join(appdir, "AppRun"))
        with open(os.path.join(appdir, "dbz-studio.desktop"), "w") as f:
            f.write(DESKTOP)
        with open(os.path.join(appdir, "dbz-studio.png"), "wb") as f:
            f.write(icon_png())
        os.symlink("dbz-studio.png", os.path.join(appdir, ".DirIcon"))
        sq = os.path.join(top, "image.squashfs")
        run(["mksquashfs", appdir, sq, "-root-owned", "-noappend", "-comp", "zstd", "-quiet"])
        img = os.path.join(args.out, name + ".AppImage")
        with open(img, "wb") as o:
            for part in (args.appimage_runtime, sq):
                with open(part, "rb") as i:
                    shutil.copyfileobj(i, o)
        os.chmod(img, 0o755)
    print("appimage:", img)


WIN_SYSTEM = re.compile(r"^(api-ms-win-.*|kernel32|user32|gdi32|shell32|ole32|oleaut32|advapi32|comdlg32|comctl32|"
                        r"ws2_32|winmm|imm32|version|setupapi|uxtheme|dwmapi|shlwapi|netapi32|userenv|mpr|"
                        r"authz|d3d9|d3d11|d3d12|dxgi|dwrite|d2d1|dcomp|wtsapi32|crypt32|bcrypt|ntdll|winspool\.drv|"
                        r"secur32|iphlpapi|dnsapi|ucrtbase|msvcrt|cfgmgr32|hid|rpcrt4|shcore|dxguid|"
                        r"opengl32|glu32|winhttp|ncrypt|wintrust|runtimeobject|propsys|powrprof|wininet|urlmon|uiautomationcore)\.dll$",
                        re.IGNORECASE)


def pe_imports(path):
    out = subprocess.run([args_objdump, "-p", path], capture_output=True, text=True, check=True).stdout
    return re.findall(r"DLL Name: (\S+)", out)


def windows(args):
    global args_objdump
    args_objdump = args.objdump
    name = "DBZ-Studio-%s-Windows-x86_64" % args.version
    pkg = os.path.join(args.out, name)
    shutil.rmtree(pkg, ignore_errors=True)
    os.makedirs(os.path.join(pkg, "platforms"))
    os.makedirs(os.path.join(pkg, "imageformats"))
    os.makedirs(os.path.join(pkg, "styles"))
    shutil.copy(args.exe, os.path.join(pkg, "dbz-studio.exe"))
    run([args.strip, "--strip-all", os.path.join(pkg, "dbz-studio.exe")])
    plug = os.path.join(args.qt, "plugins")
    shutil.copy(os.path.join(plug, "platforms", "qwindows.dll"), os.path.join(pkg, "platforms"))
    for f in sorted(os.listdir(os.path.join(plug, "imageformats"))):
        if f.endswith(".dll"):
            shutil.copy(os.path.join(plug, "imageformats", f), os.path.join(pkg, "imageformats"))
    for f in sorted(os.listdir(os.path.join(plug, "styles"))) if os.path.isdir(os.path.join(plug, "styles")) else []:
        if f.endswith(".dll"):
            shutil.copy(os.path.join(plug, "styles", f), os.path.join(pkg, "styles"))
    dirs = args.dll_dir
    todo = [os.path.join(r, f) for r, _, fs in os.walk(pkg) for f in fs if f.endswith((".exe", ".dll"))]
    seen, copied, unknown = set(), [], set()
    while todo:
        b = todo.pop()
        for dll in pe_imports(b):
            k = dll.lower()
            if k in seen:
                continue
            seen.add(k)
            if WIN_SYSTEM.match(dll):
                continue
            src = next((os.path.join(d, f) for d in dirs if os.path.isdir(d) for f in os.listdir(d) if f.lower() == k), None)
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
    for r, _, fs in os.walk(pkg):
        for f in fs:
            if f.endswith(".dll") and r != pkg:
                run([args.strip, "--strip-unneeded", os.path.join(r, f)])
    licenses(pkg, args)
    readme(pkg, args, "Lancer : dbz-studio.exe.")
    print("bundled:", ", ".join(sorted(copied)))
    print("programs: dbz-studio.exe")
    z = os.path.join(args.out, name + ".zip")
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for r, _, fs in os.walk(pkg):
            for f in sorted(fs):
                p = os.path.join(r, f)
                zf.write(p, os.path.join(name, os.path.relpath(p, pkg)))
    print("archive:", z)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("target", choices=("linux", "windows"))
    ap.add_argument("--exe", required=True)
    ap.add_argument("--qt", required=True, help="Qt prefix of the target (lib/ or bin/, plugins/)")
    ap.add_argument("--qt-src", required=True, help="qtbase source folder (licenses)")
    ap.add_argument("--qt-version", required=True)
    ap.add_argument("--sdl-version", required=True)
    ap.add_argument("--sdl-license", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--extra-lib", default="", help="linux: more library folders (SDL3)")
    ap.add_argument("--appimage-runtime", help="linux: AppImage type 2 runtime")
    ap.add_argument("--dll-dir", action="append", default=[], help="windows: folders holding the DLLs")
    ap.add_argument("--objdump", default="objdump")
    ap.add_argument("--strip", default="strip")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    (linux if args.target == "linux" else windows)(args)


if __name__ == "__main__":
    main()
