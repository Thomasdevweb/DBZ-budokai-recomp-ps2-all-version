#!/usr/bin/env python3
"""FR : Fabrique l'APK Android sous Windows, sans WSL ni Podman (DEC-162).

Android APK built on Windows from the working tree, for tests on a phone
(the released APK stays scripts/package_android.sh, from a commit):

    python scripts/package_android_windows.py WORKDIR ICON [--debuggable] [--beside]

WORKDIR (outside the repository) holds the tools, already unpacked:
    ndk/android-ndk-r27d  bt/android-15 (build-tools 35)  pf/android-35
    src/SDL3-*            zig-a64 (Zig, aarch64-linux)
    sdl3 (SDL3 installed for arm64)  b (the engine, built with the NDK)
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

    st = work / "stage"  # made by this script only
    shutil.rmtree(st, ignore_errors=True)
    lib = st / "apk/lib/arm64-v8a"
    lib.mkdir(parents=True)
    for src, dst in LIBS.items():
        run(strip, "--strip-unneeded", "-o", lib / dst, work / "b" / src)
    run(strip, "--strip-unneeded", "-o", lib / "libSDL3.so", work / "sdl3/lib/libSDL3.so")
    shutil.copy(work / "zig-a64/zig", lib / "libzig.so")

    # engine headers and the reduced Zig library, for the build on the phone
    tc = st / "apk/assets/toolchain"
    (tc / "include/runtime").mkdir(parents=True)
    for h in (repo / "engine/runtime").glob("*.h"):
        shutil.copy(h, tc / "include/runtime")
    zl, zd = work / "zig-a64/lib", tc / "zig-lib"
    zd.mkdir()
    for f in ("c.zig", "compiler_rt.zig", "zig.h", "ubsan_rt.zig"):
        shutil.copy(zl / f, zd)
    for d in ("compiler_rt", "std", "include", "libc/include/generic-musl", "libc/include/aarch64-linux-musl",
              "libc/include/any-linux-any"):
        shutil.copytree(zl / d, zd / d)

    classes, dex, res = st / "classes", st / "dex", st / "res"
    for d in (classes, dex, res):
        d.mkdir()
    java = [*(sdl_src / "android-project/app/src/main/java").rglob("*.java"), *(repo / "android/java").rglob("*.java")]
    (st / "java.txt").write_text("\n".join('"%s"' % p.as_posix() for p in java), encoding="utf-8")
    run(jdk / "bin/javac", "-encoding", "UTF-8", "-nowarn", "-source", "8", "-target", "8", "-bootclasspath", jar, "-d", classes,
        "@" + str(st / "java.txt"), env=env, stderr=subprocess.DEVNULL)
    run(jdk / "bin/jar", "cf", st / "classes.jar", "-C", classes, ".", env=env)
    run(jdk / "bin/java", "-cp", bt / "lib/d8.jar", "com.android.tools.r8.D8", "--release", "--min-api", "29", "--lib", jar,
        "--output", dex, st / "classes.jar", env=env)
    im = Image.open(icon).convert("RGBA")
    for d, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        (res / f"mipmap-{d}").mkdir()
        im.resize((s, s), Image.LANCZOS).save(res / f"mipmap-{d}/ic_launcher.png")
    run(bt / "aapt2.exe", "compile", "--dir", res, "-o", st / "res.zip")
    manifest = (repo / "android/AndroidManifest.xml").read_text(encoding="utf-8")
    if beside:  # the Java classes keep their package: full names in the manifest
        for a, b in (('package="org.ps2native.dbzbudokai"', 'package="org.ps2native.dbzbudokai.test"'),
                     ('android:name=".', 'android:name="org.ps2native.dbzbudokai.'),
                     ('android:label="DBZ Budokai Recomp"', 'android:label="DBZ Recomp TEST"')):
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
