#!/usr/bin/env python3
"""FR : Fabrique l'APK Android sous Windows, sans WSL ni Podman (DEC-162).

Android APK built on Windows from the working tree, for tests on a phone
(the released APK stays scripts/package_android.sh, from a commit):

    python scripts/package_android_windows.py WORKDIR ICON [--debuggable] [--beside] [--version=X.Y.Z]

WORKDIR (outside the repository) holds the tools, already unpacked:
    ndk/android-ndk-r27d  bt/android-15 (build-tools 35)  pf/android-35
    src/SDL3-*            zig-a64 and zig-a64-0.13 (Zig 0.14.1 and 0.13.0, aarch64-linux)
    sdl3 (SDL3 installed for arm64)  b (the engine, built with the NDK)
    qt/a64 (Qt 6.8.3 for android_arm64_v8a)  bq (the launcher, target dbz-launcher,
    built with the NDK, ANDROID_STL=c++_shared and this Qt; DEC-203)
Same layout of the APK as package_android.sh. --debuggable: adb run-as and
simpleperf work on it (never for a release). --beside: another application
id (org.ps2native.dbzbudokai.test), installed next to the player's own version,
whose build and saves stay untouched. Output: WORKDIR/dist/*.apk.
Needs Python with Pillow and a JDK (JAVA_HOME, or Android's own openjdk).
"""
import glob
import os
import pathlib
import secrets
import shutil
import subprocess
import sys
import zipfile

from PIL import Image

QT_LIBS = ["Core", "Gui", "Widgets", "Network"]
QT_PLUGINS = ["platforms_qtforandroid", "imageformats_qjpeg"]
# DEC-206: two Zig, the launcher takes the one the phone can run
# (lc_android_old_zig): 0.14 needs statx(), absent from the kernels before
# Linux 4.11 (Galaxy A20e: 4.4); 0.13 runs on all of them.
ZIGS = (("zig-a64", "libzig.so", "zig-lib"), ("zig-a64-0.13", "libzigold.so", "zig-lib-old"))

LIBS = {"libps2game.so": "libps2game.so", "libps2launcher.so": "libps2launcher.so",
        "ps2-recomp": "libps2recomp.so", "ps2-vurecomp": "libps2vurecomp.so"}


def run(*args, **kw):
    return subprocess.run([str(a) for a in args], check=True, **kw)


def java_home():
    if os.environ.get("JAVA_HOME"):
        return pathlib.Path(os.environ["JAVA_HOME"])
    found = sorted(glob.glob(r"C:\Program Files\Android\openjdk\jdk-*"))
    if not found:
        sys.exit("no JDK found: set JAVA_HOME")
    return pathlib.Path(found[-1])


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    options = {a for a in sys.argv[1:] if a.startswith("--")}
    release = next((o.split("=", 1)[1] for o in options if o.startswith("--version=")), "")
    options = {o for o in options if not o.startswith("--version=")}
    if options - {"--debuggable", "--beside"}:
        sys.exit(__doc__)
    debuggable, beside = "--debuggable" in options, "--beside" in options
    if len(args) != 2:
        sys.exit(__doc__)
    repo = pathlib.Path(__file__).resolve().parent.parent
    work, icon = pathlib.Path(args[0]).resolve(), pathlib.Path(args[1]).resolve()
    if work == repo or repo in work.parents:
        sys.exit("WORKDIR must be outside the repository")
    jdk = java_home()
    env = dict(os.environ, JAVA_HOME=str(jdk), PATH=str(jdk / "bin") + os.pathsep + os.environ["PATH"])
    bt = work / "bt" / "android-15"
    jar = work / "pf" / "android-35" / "android.jar"
    strip = work / "ndk/android-ndk-r27d/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe"
    sdl_src = next((work / "src").glob("SDL3-*"))
    git = lambda *a: subprocess.run(["git", "-C", str(repo), *a], check=True, capture_output=True, text=True).stdout.strip()
    count = git("rev-list", "--count", "HEAD")
    version = f"0.0.{count}+git{git('rev-parse', '--short', 'HEAD')}" + ("-dirty" if git("status", "--porcelain") else "")
    version = release or version  # a published one

    st = work / "stage"  # made by this script only
    shutil.rmtree(st, ignore_errors=True)
    lib = st / "apk/lib/arm64-v8a"
    lib.mkdir(parents=True)
    for src, dst in LIBS.items():
        run(strip, "--strip-unneeded", "-o", lib / dst, work / "b" / src)
    run(strip, "--strip-unneeded", "-o", lib / "libSDL3.so", work / "sdl3/lib/libSDL3.so")
    for src, dst, _ in ZIGS:
        shutil.copy(work / src / "zig", lib / dst)
    # DEC-203: the Opendbzdc launcher and the Qt libraries it uses
    abi, qt = "arm64-v8a", work / "qt/a64"
    qt_files = [qt / f"lib/libQt6{n}_{abi}.so" for n in QT_LIBS]
    qt_files += [qt / f"plugins/{n.split('_')[0]}/libplugins_{n}_{abi}.so" for n in QT_PLUGINS]
    sysroot = work / "ndk/android-ndk-r27d/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/aarch64-linux-android"
    for f in [next((work / "bq").rglob(f"libopendbzdc_{abi}.so")), sysroot / "libc++_shared.so", *qt_files]:
        run(strip, "--strip-unneeded", "-o", lib / f.name, f)
    shutil.copytree(repo / "launcher-qt/assets", st / "apk/assets/launcher", ignore=shutil.ignore_patterns("*.md"))

    # engine headers and the reduced Zig library, for the build on the phone
    tc = st / "apk/assets/toolchain"
    (tc / "include/runtime").mkdir(parents=True)
    for h in (repo / "engine/runtime").glob("*.h"):
        shutil.copy(h, tc / "include/runtime")
    for src, _, dst in ZIGS:
        zl, zd = work / src / "lib", tc / dst
        zd.mkdir()
        for f in ("c.zig", "compiler_rt.zig", "zig.h", "ubsan_rt.zig"):
            if (zl / f).is_file():  # ubsan_rt.zig: 0.14 only
                shutil.copy(zl / f, zd)
        for d in ("compiler_rt", "std", "include", "libc/include/generic-musl", "libc/include/aarch64-linux-musl",
                  "libc/include/any-linux-any"):
            shutil.copytree(zl / d, zd / d)

    # licences of what travels in the APK (DEC-203)
    lic = st / "apk/assets/licenses"
    lic.mkdir(parents=True)
    for src, name in ((work / "qt/src/LICENSES/LGPL-3.0-only.txt", "Qt-LGPL-3.0-only.txt"), (work / "qt/src/LICENSES/GPL-3.0-only.txt", "Qt-GPL-3.0-only.txt"),
                      (sdl_src / "LICENSE.txt", "SDL3.txt"), (work / "zig-a64-0.13/LICENSE", "Zig.txt"),
                      (repo / "launcher-qt/ui/style/fonts/Kanit-OFL.txt", "Kanit-OFL.txt"), (repo / "docs/technical/THIRD_PARTY.md", "THIRD_PARTY.md")):
        shutil.copy(src, lic / name)

    classes, dex, res = st / "classes", st / "dex", st / "res"
    for d in (classes, dex, res):
        d.mkdir()
    java = [*(sdl_src / "android-project/app/src/main/java").rglob("*.java"),
            *(qt / "src/android/java/src").rglob("*.java"), *(repo / "android/java").rglob("*.java")]
    (st / "java.txt").write_text("\n".join('"%s"' % p.as_posix() for p in java), encoding="utf-8")
    run(jdk / "bin/javac", "-encoding", "UTF-8", "-nowarn", "-source", "8", "-target", "8", "-bootclasspath", jar, "-cp", qt / "jar/Qt6Android.jar", "-d", classes,
        "@" + str(st / "java.txt"), env=env, stderr=subprocess.DEVNULL)
    run(jdk / "bin/jar", "cf", st / "classes.jar", "-C", classes, ".", env=env)
    run(jdk / "bin/java", "-cp", bt / "lib/d8.jar", "com.android.tools.r8.D8", "--release", "--min-api", "29", "--lib", jar,
        "--output", dex, st / "classes.jar", qt / "jar/Qt6Android.jar", env=env)
    im = Image.open(icon).convert("RGBA")
    for d, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        (res / f"mipmap-{d}").mkdir()
        im.resize((s, s), Image.LANCZOS).save(res / f"mipmap-{d}/ic_launcher.png")
    # what androiddeployqt writes: the libraries Qt's activity loads first
    def array(name, items):
        return f'<array name="{name}">' + "".join(f"<item>{abi};{i}</item>" for i in items) + "</array>"
    (res / "values").mkdir()
    (res / "values/libs.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n<resources>' + array("bundled_libs", []) + array("qt_libs", ["c++_shared", *(f"Qt6{n}_{abi}" for n in QT_LIBS)])
        + array("load_local_libs", [":".join(f.name for f in qt_files[len(QT_LIBS):])])
        + '<string name="static_init_classes"></string><string name="use_local_qt_libs">1</string>'
          '<string name="bundle_local_qt_libs">1</string><string name="system_libs_prefix"></string></resources>\n', encoding="utf-8")
    run(bt / "aapt2.exe", "compile", "--dir", res, "-o", st / "res.zip")
    manifest = (repo / "android/AndroidManifest.xml").read_text(encoding="utf-8")
    if beside:  # the Java classes keep their package: full names in the manifest
        for a, b in (('package="org.ps2native.dbzbudokai"', 'package="org.ps2native.dbzbudokai.test"'),
                     ('android:name=".', 'android:name="org.ps2native.dbzbudokai.'),
                     ('android:label="Opendbzdc"', 'android:label="Opendbzdc TEST"')):
            if a not in manifest:
                sys.exit(f"AndroidManifest.xml: {a} not found")
            manifest = manifest.replace(a, b)
    (st / "AndroidManifest.xml").write_text(manifest, encoding="utf-8")
    run(bt / "aapt2.exe", "link", "-o", st / "base.apk", "-I", jar, "--manifest", st / "AndroidManifest.xml", st / "res.zip",
        "--min-sdk-version", "29", "--target-sdk-version", "35", "--version-code", count, "--version-name", version,
        *(["--debug-mode"] if debuggable else []))
    with zipfile.ZipFile(st / "base.apk", "a", zipfile.ZIP_DEFLATED, compresslevel=1 if debuggable else 9) as z:
        z.write(dex / "classes.dex", "classes.dex")
        for f in sorted((st / "apk").rglob("*")):
            if f.is_file():
                z.write(f, f.relative_to(st / "apk").as_posix())
    run(bt / "zipalign.exe", "-P", "16", "-f", "4", st / "base.apk", st / "aligned.apk")

    ks = work / "keystore"
    ks.mkdir(exist_ok=True)
    if not (ks / "beta.jks").exists():
        (ks / "beta.pass").write_text(secrets.token_urlsafe(24), encoding="ascii")
        run(jdk / "bin/keytool", "-genkeypair", "-keystore", ks / "beta.jks", "-alias", "beta", "-keyalg", "RSA", "-keysize", "3072",
            "-validity", "10000", "-storepass:file", ks / "beta.pass", "-dname", "CN=DBZ Budokai Recomp beta", stderr=subprocess.DEVNULL)
    out = work / "dist" / f"dbz-budokai-recomp-{version}-android-arm64{'-debug' if debuggable else ''}{'-beside' if beside else ''}.apk"
    out.parent.mkdir(exist_ok=True)
    signer = [jdk / "bin/java", "-jar", bt / "lib/apksigner.jar"]
    run(*signer, "sign", "--ks", ks / "beta.jks", "--ks-pass", f"file:{ks / 'beta.pass'}", "--out", out, st / "aligned.apk", env=env)
    run(*signer, "verify", out, env=env)
    print(out)


main()
