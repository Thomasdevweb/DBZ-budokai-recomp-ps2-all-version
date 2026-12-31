#!/usr/bin/env bash
# FR : Fabrique l'APK bêta Android (lanceur + jeu recompilé sur le téléphone) avec Podman.
# Android beta APK (DEC-109), built on this machine with rootless Podman:
#
#   scripts/package_android.sh WORKDIR ICON.(png|webp|jpg)   (the project's: docs/images/opendbzdc_logo.jpg)
#
# The APK holds the launcher (libps2launcher.so), the game host
# (libps2game.so), SDL3, the two recompilers and Zig for arm64 (programs
# packaged as lib*.so, the only files an app may run), the engine headers and
# a reduced copy of Zig's library (assets/toolchain). On the phone the
# launcher reads the player's ISO, recompiles and compiles the game there
# (game.so), as on the PC: no game data is in the APK.
#
# Steps, in a container (Ubuntu 24.04, JDK 17, CMake 3.31.6):
#   1. downloads checked: Android NDK r27d, build-tools 35, platform 35
#      (SHA-1 of Google's repository index), SDL3 (SHA-256 of the CI), Zig
#      for x86-64 and arm64 (minisign key of the CI);
#   2. SDL3 and the engine built with the NDK (arm64-v8a, Android 10 / API
#      29 and later, 16 KiB pages allowed);
#   3. checks: the arm64 fiber switch (test fiber, musl build run by
#      qemu-aarch64) and a one-function game module compiled by the bundled
#      Zig flags and linked against libps2game.so (every symbol resolved);
#   4. Java (SDL3's activity classes and android/java), resources (icon at
#      the 5 densities from ICON, kept outside the repository), aapt2, d8,
#      zipalign, apksigner. The signing key is made once in WORKDIR/keystore
#      (an update installs over the previous APK only with the same key).
#
# Output: WORKDIR/dist/android/*.apk and SHA256SUMS.txt. WORKDIR must be
# outside the repository; nothing in it is removed (downloads and the image
# are reused). Uncommitted changes are not packaged (git archive of HEAD).
set -euo pipefail

NDK=android-ndk-r27d-linux.zip;  NDK_SHA1=22105e410cf29afcf163760cc95522b9fb981121
BT=build-tools_r35_linux.zip;    BT_SHA1=2cfaa0bbb2336e9ec18ed3ecea84fa2e2af607bc
PF=platform-35_r02.zip;          PF_SHA1=0bb560a90a7a2cbd0dd8348224d518b638fe7949
CMAKE_VERSION=3.31.6

[ $# -eq 2 ] || { echo "usage: $0 WORKDIR ICON" >&2; exit 2; }
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
work=$(realpath -m "$1")
icon=$(realpath "$2")
case "$work/" in "$repo"/*) echo "WORKDIR must be outside the repository" >&2; exit 2 ;; esac
[ -f "$icon" ] || { echo "icon not found: $icon" >&2; exit 2; }
command -v podman >/dev/null || { echo "podman not found" >&2; exit 2; }

wf="$repo/.github/workflows/build.yml"
val() {
    local v
    v=$(grep -m1 -E "^ +$1: \"" "$wf" | sed -E 's/^[^"]*"([^"]*)".*/\1/')
    [ -n "$v" ] || { echo "$1 not found in $wf" >&2; exit 2; }
    printf '%s' "$v"
}
ZIG_VERSION=$(val ZIG_VERSION); ZIG_PUBKEY=$(val ZIG_PUBKEY)
SDL_VERSION=$(val SDL_VERSION); SDL_SHA256=$(val SDL_SHA256)

sha=$(git -C "$repo" rev-parse --short HEAD)
count=$(git -C "$repo" rev-list --count HEAD)
version="0.0.$count+git$sha"
src="$work/src-$sha"
mkdir -p "$work/dl" "$src" "$work/dist/android" "$work/keystore"
git -C "$repo" archive --format=tar HEAD | tar -x -C "$src"
cp "$icon" "$work/icon-input"
echo "== source: HEAD $sha ($version) in $src"
git -C "$repo" diff --quiet HEAD -- || echo "   (uncommitted changes are not in the APK)"

# 1. downloads, checked
cd "$work/dl"
for f in "$NDK" "$BT" "$PF"; do
    [ -f "$f" ] || curl -fsSLo "$f" "https://dl.google.com/android/repository/$f"
done
printf '%s  %s\n%s  %s\n%s  %s\n' "$NDK_SHA1" "$NDK" "$BT_SHA1" "$BT" "$PF_SHA1" "$PF" > sums.sha1
sha1sum -c sums.sha1
f="SDL3-$SDL_VERSION.tar.gz"
[ -f "$f" ] || curl -fsSLo "$f" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/$f"
echo "$SDL_SHA256  $f" | sha256sum -c -
for f in "zig-x86_64-linux-$ZIG_VERSION.tar.xz" "zig-aarch64-linux-$ZIG_VERSION.tar.xz"; do
    [ -f "$f" ] || curl -fsSLo "$f" "https://ziglang.org/download/$ZIG_VERSION/$f"
    [ -f "$f.minisig" ] || curl -fsSLo "$f.minisig" "https://ziglang.org/download/$ZIG_VERSION/$f.minisig"
done

image="ps2native-android:ndk27d-bt35-p35-cmake$CMAKE_VERSION"
podman build -t "$image" -f - "$work/dl" <<EOF
FROM docker.io/library/ubuntu:24.04
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
    openjdk-17-jdk-headless unzip zip ninja-build python3 python3-pip python3-pil curl ca-certificates minisign \
    qemu-user xz-utils glslang-tools >/dev/null && rm -rf /var/lib/apt/lists/* && \
    python3 -m pip install -q --no-cache-dir --break-system-packages "cmake==$CMAKE_VERSION"
COPY $NDK $BT $PF sums.sha1 /tmp/dl/
RUN cd /tmp/dl && sha1sum -c sums.sha1 && mkdir -p /opt/sdk/build-tools /opt/sdk/platforms /opt/sdk/ndk && \
    unzip -q $NDK -d /opt/sdk/ndk && mv /opt/sdk/ndk/android-ndk-r27d /opt/sdk/ndk/27d && \
    unzip -q $BT -d /opt/sdk/build-tools && mv /opt/sdk/build-tools/android-15 /opt/sdk/build-tools/35.0.0 && \
    unzip -q $PF -d /opt/sdk/platforms && rm -rf /tmp/dl
ENV ANDROID_HOME=/opt/sdk ANDROID_NDK=/opt/sdk/ndk/27d
EOF

# 2-4. in the container
# parallel compile jobs: bounded so the build fits a small VM (8 GB laptop,
# WSL gets half); PS2_ANDROID_JOBS overrides
podman run --rm -e CMAKE_BUILD_PARALLEL_LEVEL="${PS2_ANDROID_JOBS:-4}" -v "$src:/src:ro" -v "$work/dl:/dl:ro" -v "$work:/w" -w /w \
    -e VERSION="$version" -e CODE="$count" -e SDL_VERSION="$SDL_VERSION" -e ZIG_VERSION="$ZIG_VERSION" \
    -e ZIG_PUBKEY="$ZIG_PUBKEY" "$image" bash -euc '
trap "echo \"failed (line \$LINENO): \$BASH_COMMAND\" >&2" ERR
NDKB=$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
TC=$ANDROID_NDK/build/cmake/android.toolchain.cmake
BT=$ANDROID_HOME/build-tools/35.0.0
JAR=$ANDROID_HOME/platforms/android-35/android.jar
ANDROID_ARGS="-DCMAKE_TOOLCHAIN_FILE=$TC -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=29 -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON -DCMAKE_BUILD_TYPE=Release"
for z in x86_64 aarch64; do
    minisign -Vm /dl/zig-$z-linux-$ZIG_VERSION.tar.xz -P "$ZIG_PUBKEY"
    mkdir -p /tmp/zig-$z && tar -xJf /dl/zig-$z-linux-$ZIG_VERSION.tar.xz -C /tmp/zig-$z --strip-components=1
done

echo "== SDL3 $SDL_VERSION for Android arm64"
tar -xzf /dl/SDL3-$SDL_VERSION.tar.gz -C /tmp
cmake -S /tmp/SDL3-$SDL_VERSION -B /tmp/sdl-b -G Ninja $ANDROID_ARGS -DCMAKE_INSTALL_PREFIX=/tmp/sdl3 \
    -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_EXAMPLES=OFF >/dev/null
cmake --build /tmp/sdl-b >/dev/null && cmake --install /tmp/sdl-b >/dev/null

echo "== engine for Android arm64"
cmake -S /src -B /tmp/b -G Ninja $ANDROID_ARGS -DSDL3_DIR=/tmp/sdl3/lib/cmake/SDL3 -DCMAKE_FIND_ROOT_PATH=/tmp/sdl3 \
    -DPS2_BUILD_STUDIO=OFF -DPS2_VERSION_OVERRIDE="$VERSION" >/dev/null
cmake --build /tmp/b --target ps2-game ps2-launcher ps2-recomp ps2-vurecomp >/tmp/build.txt 2>&1 || { tail -40 /tmp/build.txt; exit 1; }

echo "== check: arm64 fiber switch (musl build, qemu-aarch64)"
export ZIG_GLOBAL_CACHE_DIR=/tmp/zc ZIG_LOCAL_CACHE_DIR=/tmp/zc
/tmp/zig-x86_64/zig cc -target aarch64-linux-musl -O2 -static -I/src/engine /src/tests/kernel/test_fiber.c \
    /src/engine/platform/ps2_fiber.c -o /tmp/fiber-a64
qemu-aarch64 /tmp/fiber-a64

echo "== toolchain for the phone: engine headers + reduced Zig library"
st=/tmp/stage; mkdir -p $st/lib/arm64-v8a $st/assets/toolchain/include/runtime $st/assets/toolchain/zig-lib/libc/include
cp /src/engine/runtime/*.h $st/assets/toolchain/include/runtime/
L=/tmp/zig-aarch64/lib; T=$st/assets/toolchain/zig-lib
cp -r $L/c.zig $L/compiler_rt $L/compiler_rt.zig $L/std $L/include $L/zig.h $L/ubsan_rt.zig $T/
cp -r $L/libc/include/generic-musl $L/libc/include/aarch64-linux-musl $L/libc/include/any-linux-any $T/libc/include/

echo "== check: a game module as the phone builds it (launcher flags), linked against libps2game.so"
cat > /tmp/m.c <<C
#include "runtime/ps2_runtime.h"
#include "runtime/ps2_vu1.h"
#define PS2_EXPORT __attribute__((visibility("default")))
void f_00100000(Ps2Ctx* c) { ps2_fault(c, PS2_FAULT_UNSUPPORTED, 0x00100000u, 0u); }
PS2_EXPORT const Ps2FuncEntry ps2_module_functions[] = {{0x00100000u, f_00100000}};
PS2_EXPORT const size_t ps2_module_function_count = 1;
PS2_EXPORT const Ps2VuImage ps2_vu1_images[1] = {{0, 0, 0, 0, 0}};
PS2_EXPORT const size_t ps2_vu1_image_count = 0;
C
ZIG_LIB_DIR=$T /tmp/zig-x86_64/zig cc -target aarch64-linux-musl -std=c11 -O2 -w -mcpu=generic -ffp-contract=off -fPIC \
    -fvisibility=hidden -I$st/assets/toolchain/include -c /tmp/m.c -o /tmp/m.o
ZIG_LIB_DIR=$T /tmp/zig-x86_64/zig cc -target aarch64-linux-musl -nostdlib -shared /tmp/m.o /tmp/b/libps2game.so -o /tmp/game.so
$NDKB/llvm-readelf -d /tmp/game.so | grep -q "NEEDED.*\[libps2game.so\]"
LC_ALL=C $NDKB/llvm-nm -D --undefined-only /tmp/game.so | awk "{print \$2}" | sort > /tmp/und.txt
LC_ALL=C $NDKB/llvm-nm -D --defined-only /tmp/b/libps2game.so | awk "{print \$3}" | sort > /tmp/def.txt
missing=$(LC_ALL=C comm -23 /tmp/und.txt /tmp/def.txt)
[ -z "$missing" ] || { echo "symbols missing from libps2game.so: $missing"; exit 1; }
echo "game module: $(wc -l < /tmp/und.txt) symbols, all in libps2game.so"

echo "== native libraries"
cp /tmp/sdl3/lib/libSDL3.so $st/lib/arm64-v8a/
cp /tmp/b/libps2game.so /tmp/b/libps2launcher.so $st/lib/arm64-v8a/
cp /tmp/b/ps2-recomp $st/lib/arm64-v8a/libps2recomp.so
cp /tmp/b/ps2-vurecomp $st/lib/arm64-v8a/libps2vurecomp.so
cp /tmp/zig-aarch64/zig $st/lib/arm64-v8a/libzig.so
for f in libSDL3.so libps2game.so libps2launcher.so libps2recomp.so libps2vurecomp.so; do
    $NDKB/llvm-strip --strip-unneeded $st/lib/arm64-v8a/$f
done
for f in $st/lib/arm64-v8a/*.so; do # 16 KiB pages (Android 15 devices)
    for al in $($NDKB/llvm-readelf -lW $f | grep " LOAD " | awk "{print \$NF}"); do
        [ $((al)) -ge 16384 ] || { echo "$f: LOAD aligned on $al, below 16 KiB"; exit 1; }
    done
done

echo "== Java, resources, APK"
mkdir -p /tmp/java /tmp/classes /tmp/dex /tmp/res
cp -r /tmp/SDL3-$SDL_VERSION/android-project/app/src/main/java/org /tmp/java/
cp -r /src/android/java/org /tmp/java/
javac -encoding UTF-8 -nowarn -source 8 -target 8 -bootclasspath $JAR -d /tmp/classes $(find /tmp/java -name "*.java") >/tmp/javac.txt 2>&1 || { cat /tmp/javac.txt; exit 1; }
$BT/d8 --release --min-api 29 --lib $JAR --output /tmp/dex $(find /tmp/classes -name "*.class")
python3 -I - <<PY
from PIL import Image
im = Image.open("/w/icon-input").convert("RGBA")
for d, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
    import os
    os.makedirs(f"/tmp/res/mipmap-{d}", exist_ok=True)
    im.resize((s, s), Image.LANCZOS).save(f"/tmp/res/mipmap-{d}/ic_launcher.png")
PY
$BT/aapt2 compile --dir /tmp/res -o /tmp/res.zip
$BT/aapt2 link -o /tmp/base.apk -I $JAR --manifest /src/android/AndroidManifest.xml /tmp/res.zip \
    --min-sdk-version 29 --target-sdk-version 35 --version-code "$CODE" --version-name "$VERSION"
cp /tmp/dex/classes.dex $st/
(cd $st && zip -q -r /tmp/base.apk classes.dex lib assets)
$BT/zipalign -P 16 -f 4 /tmp/base.apk /tmp/aligned.apk
if [ ! -f /w/keystore/beta.jks ]; then
    head -c 24 /dev/urandom | base64 | tr -d "/+=" > /w/keystore/beta.pass
    keytool -genkeypair -keystore /w/keystore/beta.jks -alias beta -keyalg RSA -keysize 3072 -validity 10000 \
        -storepass "$(cat /w/keystore/beta.pass)" -dname "CN=DBZ Budokai Recomp beta" >/dev/null 2>&1
fi
out=/w/dist/android/dbz-budokai-recomp-$VERSION-android-arm64-beta.apk
$BT/apksigner sign --ks /w/keystore/beta.jks --ks-pass file:/w/keystore/beta.pass --out "$out" /tmp/aligned.apk
$BT/apksigner verify "$out"
$BT/aapt2 dump badging "$out" | grep -E "^package|^sdkVersion|^targetSdkVersion|^native-code|launchable"
ls -la "$out"
(cd /w/dist/android && sha256sum "$(basename "$out")" > SHA256SUMS.txt && cat SHA256SUMS.txt)
'
