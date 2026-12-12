#!/usr/bin/env bash
# FR : Fabrique les paquets de DBZ Studio (Linux : AppImage et .tar.gz ; Windows : .zip) avec Podman, Qt compilé depuis ses sources (DEC-103).
# DBZ Studio's own packages (DEC-103), built on this machine with rootless
# Podman, apart from the game's packages (scripts/package_local.sh).
#
#   scripts/package_studio.sh WORKDIR [linux] [windows]   (default: both)
#
# Qt 6 (qtbase + qtimageformats, LTS, LGPL v3) is compiled from its source
# archives (sha256 below, as published on download.qt.io), without OpenGL,
# D-Bus, ICU or OpenSSL, with its own zlib / libpng / libjpeg / HarfBuzz /
# PCRE2: few system libraries are needed.
# linux:   Ubuntu 22.04 (glibc 2.35, its GCC 11 and libstdc++), SDL3 from
#          its pinned source; the AppImage type 2 runtime of the workflow.
# windows: cross-compiled with llvm-mingw (UCRT, libc++) on top of the
#          image of scripts/package_local.sh (built there first): a host Qt
#          (moc, rcc) then Qt for Windows. Never run here: no Windows.
# WORKDIR (outside the repository) receives the committed tree of HEAD,
# the downloads and dist/.
set -euo pipefail

QT_VERSION="6.8.3"
QTBASE_SHA256="56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80"
QTIMAGEFORMATS_SHA256="049bfb99845e4801672aca07c3c4fc4c140f932a3a33faa899419579e33ef1c8"

[ $# -ge 1 ] || { echo "usage: $0 WORKDIR [linux] [windows]" >&2; exit 2; }
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
work=$(realpath -m "$1"); shift
case "$work/" in "$repo"/*) echo "WORKDIR must be outside the repository" >&2; exit 2 ;; esac
targets="${*:-linux windows}"
for t in $targets; do case "$t" in linux|windows) ;; *) echo "unknown target $t" >&2; exit 2 ;; esac; done
command -v podman >/dev/null || { echo "podman not found" >&2; exit 2; }

wf="$repo/.github/workflows/build.yml"
val() { grep -m1 -E "^ +$1: \"" "$wf" | sed -E 's/^[^"]*"([^"]*)".*/\1/'; }
SDL_VERSION=$(val SDL_VERSION); SDL_SHA256=$(val SDL_SHA256)
APPIMAGE_RUNTIME=$(val APPIMAGE_RUNTIME); APPIMAGE_RUNTIME_SHA256=$(val APPIMAGE_RUNTIME_SHA256)
VULKAN_HEADERS=$(val VULKAN_HEADERS)
pl="$repo/scripts/package_local.sh"
LLVM_MINGW_VERSION=$(sed -nE 's/^LLVM_MINGW_VERSION="(.*)"/\1/p' "$pl")
SPIRV_CROSS=$(sed -nE 's/^SPIRV_CROSS="(.*)"/\1/p' "$pl")
STUDIO_VERSION=$(sed -nE 's/.*set\(DBZ_STUDIO_VERSION "([^"]+)"\).*/\1/p' "$repo/CMakeLists.txt")
[ -n "$SDL_VERSION" ] && [ -n "$STUDIO_VERSION" ] && [ -n "$LLVM_MINGW_VERSION" ] || { echo "versions not found" >&2; exit 2; }

sha=$(git -C "$repo" rev-parse --short HEAD)
src="$work/src-$sha"
dl="$work/dl"
mkdir -p "$dl" "$src" "$work/dist"
git -C "$repo" archive --format=tar HEAD | tar -x -C "$src"
echo "== DBZ Studio $STUDIO_VERSION from HEAD $sha; Qt $QT_VERSION; targets: $targets"
git -C "$repo" diff --quiet HEAD -- || echo "   (uncommitted changes are not in the packages)"

qtu="https://download.qt.io/archive/qt/${QT_VERSION%.*}/$QT_VERSION/submodules"
for m in qtbase:$QTBASE_SHA256 qtimageformats:$QTIMAGEFORMATS_SHA256; do
    f="${m%%:*}-everywhere-src-$QT_VERSION.tar.xz"
    [ -f "$dl/$f" ] || curl -fsSLo "$dl/$f" "$qtu/$f"
    echo "${m#*:}  $dl/$f" | sha256sum -c -
done
[ -f "$dl/appimage-runtime-x86_64" ] || curl -fsSLo "$dl/appimage-runtime-x86_64" \
    "https://github.com/AppImage/type2-runtime/releases/download/${APPIMAGE_RUNTIME}/runtime-x86_64"
echo "$APPIMAGE_RUNTIME_SHA256  $dl/appimage-runtime-x86_64" | sha256sum -c -
cp "$repo/scripts/llvm-mingw-x86_64.cmake" "$dl/llvm-mingw-x86_64.cmake"

qtsrc="qtbase-everywhere-src-$QT_VERSION"
imgsrc="qtimageformats-everywhere-src-$QT_VERSION"
# third-party code of Qt used instead of the system's; no OpenGL, D-Bus, ICU, OpenSSL
QT_COMMON="-release -nomake examples -nomake tests -no-opengl -no-dbus -no-icu -no-openssl -qt-zlib -qt-libpng -qt-libjpeg -qt-harfbuzz -qt-pcre"

linux() {
    local image="dbzstudio-linux:qt$QT_VERSION-sdl$SDL_VERSION"
    podman build -t "$image" -f - "$dl" <<EOF
FROM docker.io/library/ubuntu:22.04
RUN echo 'Acquire::Retries "5";' > /etc/apt/apt.conf.d/80-retries && apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates build-essential ninja-build python3 python3-pip curl xz-utils git pkg-config file squashfs-tools perl \
      libfontconfig1-dev libfreetype-dev libx11-dev libx11-xcb-dev libxext-dev libxrender-dev libxkbcommon-dev libxkbcommon-x11-dev \
      libxcb1-dev libxcb-cursor-dev libxcb-icccm4-dev libxcb-image0-dev libxcb-keysyms1-dev libxcb-randr0-dev \
      libxcb-render-util0-dev libxcb-shape0-dev libxcb-shm0-dev libxcb-sync-dev libxcb-xfixes0-dev libxcb-xkb-dev \
      libxcb-util-dev libxcb-render0-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev \
      libwayland-dev wayland-protocols libdrm-dev libgbm-dev libegl1-mesa-dev libpulse-dev libasound2-dev libudev-dev \
      libdbus-1-dev && \
    python3 -m pip install --no-cache-dir "cmake==3.31.6"
COPY $qtsrc.tar.xz $imgsrc.tar.xz /tmp/
RUN echo "$QTBASE_SHA256  /tmp/$qtsrc.tar.xz" | sha256sum -c - && \
    echo "$QTIMAGEFORMATS_SHA256  /tmp/$imgsrc.tar.xz" | sha256sum -c - && \
    tar -xJf /tmp/$qtsrc.tar.xz -C /opt && tar -xJf /tmp/$imgsrc.tar.xz -C /tmp && rm /tmp/*.tar.xz
RUN mkdir /tmp/qb && cd /tmp/qb && /opt/$qtsrc/configure -prefix /opt/qt6 $QT_COMMON \
      -system-freetype -fontconfig -xcb -bundled-xcb-xinput -no-glib -no-gtk && \
    cmake --build . --parallel && cmake --install . && rm -rf /tmp/qb
RUN mkdir /tmp/qi && cd /tmp/qi && /opt/qt6/bin/qt-configure-module /tmp/$imgsrc && \
    cmake --build . --parallel && cmake --install . && rm -rf /tmp/qi /tmp/$imgsrc
RUN f="SDL3-$SDL_VERSION.tar.gz" && \
    curl -fsSLo "/tmp/\$f" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/\$f" && \
    echo "$SDL_SHA256  /tmp/\$f" | sha256sum -c - && tar -xzf "/tmp/\$f" -C /opt && \
    cmake -S "/opt/SDL3-$SDL_VERSION" -B /tmp/sdl-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/opt/sdl3 -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF \
      -DSDL_EXAMPLES=OFF -DSDL_DEPS_SHARED=ON && \
    cmake --build /tmp/sdl-build --parallel && cmake --install /tmp/sdl-build && rm -rf /tmp/sdl-build
EOF
    mkdir -p "$work/dist/studio-linux"
    podman run --rm -v "$src:/src" -v "$dl:/dl:ro" -v "$work/dist/studio-linux:/dist" -w /src \
        -e V="$STUDIO_VERSION" -e QV="$QT_VERSION" -e SV="$SDL_VERSION" "$image" bash -euc '
        cmake -S . -B build/studio -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="/opt/qt6;/opt/sdl3" -DPS2_QT_LAUNCHER=OFF >/dev/null
        cmake --build build/studio --parallel --target dbz-studio dbz-studio-tests
        QT_QPA_PLATFORM=offscreen LD_LIBRARY_PATH=/opt/sdl3/lib build/studio/dbz-studio-tests
        python3 -I scripts/package_studio.py linux --exe build/studio/dbz-studio --qt /opt/qt6 \
          --qt-src /opt/qtbase-everywhere-src-$QV --qt-version $QV --sdl-version $SV \
          --sdl-license /opt/SDL3-$SV/LICENSE.txt --version $V --out /tmp/dist --extra-lib /opt/sdl3/lib \
          --appimage-runtime /dl/appimage-runtime-x86_64 | tee /tmp/package.txt
        grep -q "highest glibc symbol needed: 2\.\(2[0-9]\|3[0-5]\)$" /tmp/package.txt
        n=DBZ-Studio-$V-Linux-x86_64
        # the packaged program, without the build tree: one picture per page
        XDG_DATA_HOME=/tmp/d1 QT_QPA_PLATFORM=offscreen DBZ_STUDIO_SCREENSHOTS=/tmp/s1 /tmp/dist/$n/dbz-studio.sh
        test "$(ls /tmp/s1 | wc -l)" = 11
        XDG_DATA_HOME=/tmp/d2 QT_QPA_PLATFORM=offscreen DBZ_STUDIO_SCREENSHOTS=/tmp/s2 APPIMAGE_EXTRACT_AND_RUN=1 /tmp/dist/$n.AppImage
        test "$(ls /tmp/s2 | wc -l)" = 11
        cp /tmp/dist/$n.tar.gz /tmp/dist/$n.AppImage /tmp/package.txt /dist/
        cp /tmp/s2/page-3.png /dist/screenshot-page-3.png'
    # a system without any development package: only what a desktop has
    podman run --rm -v "$work/dist/studio-linux:/dist:ro" docker.io/library/ubuntu:24.04 bash -euc '
        apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
          libfontconfig1 libx11-6 libx11-xcb1 libxcb1 libxcb-render0 libxcb-shm0 >/dev/null
        cd /tmp && tar -xzf /dist/DBZ-Studio-*-Linux-x86_64.tar.gz && d=$(ls -d /tmp/DBZ-Studio-*)
        for f in $d/bin/dbz-studio $d/plugins/platforms/*.so $d/plugins/imageformats/*.so; do
            LD_LIBRARY_PATH=$d/lib ldd $f | grep "not found" && { echo "$f: library missing"; exit 1; } || true
        done
        XDG_DATA_HOME=/tmp/d QT_QPA_PLATFORM=offscreen DBZ_STUDIO_SCREENSHOTS=/tmp/s $d/dbz-studio.sh
        test "$(ls /tmp/s | wc -l)" = 11 && echo "clean Ubuntu 24.04: OK"' | tee -a "$work/dist/studio-linux/package.txt"
}

windows() {
    local base="ps2native-win:llvm$LLVM_MINGW_VERSION-sdl$SDL_VERSION-vk$VULKAN_HEADERS-$SPIRV_CROSS"
    podman image exists "$base" || { echo "$base missing: run scripts/package_local.sh WORKDIR windows once" >&2; exit 2; }
    local image="dbzstudio-win:qt$QT_VERSION-llvm$LLVM_MINGW_VERSION"
    podman build -t "$image" -f - "$dl" <<EOF
FROM localhost/$base
COPY $qtsrc.tar.xz $imgsrc.tar.xz /tmp/
COPY llvm-mingw-x86_64.cmake /opt/studio-tc.cmake
RUN echo "$QTBASE_SHA256  /tmp/$qtsrc.tar.xz" | sha256sum -c - && \
    echo "$QTIMAGEFORMATS_SHA256  /tmp/$imgsrc.tar.xz" | sha256sum -c - && \
    tar -xJf /tmp/$qtsrc.tar.xz -C /opt && tar -xJf /tmp/$imgsrc.tar.xz -C /opt && rm /tmp/*.tar.xz
# host Qt: moc, rcc, uic... for the cross build
RUN mkdir /tmp/qh && cd /tmp/qh && /opt/$qtsrc/configure -prefix /opt/qt6-host $QT_COMMON -qt-freetype -no-fontconfig \
      -no-xcb -no-glib -no-gtk && cmake --build . --parallel && cmake --install . && rm -rf /tmp/qh
RUN mkdir /tmp/qw && cd /tmp/qw && /opt/$qtsrc/configure -prefix /opt/qt6-win -qt-host-path /opt/qt6-host \
      -xplatform win32-clang-g++ $QT_COMMON -qt-freetype -- -DCMAKE_TOOLCHAIN_FILE=/opt/studio-tc.cmake && \
    cmake --build . --parallel && cmake --install . && rm -rf /tmp/qw
RUN mkdir /tmp/qi && cd /tmp/qi && /opt/qt6-win/bin/qt-configure-module /opt/$imgsrc && \
    cmake --build . --parallel && cmake --install . && rm -rf /tmp/qi
EOF
    mkdir -p "$work/dist/studio-windows"
    podman run --rm -v "$src:/src" -v "$work/dist/studio-windows:/dist" -w /src \
        -e V="$STUDIO_VERSION" -e QV="$QT_VERSION" -e SV="$SDL_VERSION" -e QT6_MINGW=/opt/qt6-win "$image" bash -euc '
        cmake -S . -B build/studio-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=scripts/llvm-mingw-x86_64.cmake -DPS2_QT_LAUNCHER=OFF \
          -DQT_HOST_PATH=/opt/qt6-host -DPS2_SPIRV_CROSS=/opt/spirv-cross/bin/spirv-cross | grep -E "Qt 6|DBZ Studio" || true
        cmake --build build/studio-win --parallel --target dbz-studio
        python3 -I scripts/package_studio.py windows --exe build/studio-win/dbz-studio.exe --qt /opt/qt6-win \
          --qt-src /opt/qtbase-everywhere-src-$QV --qt-version $QV --sdl-version $SV \
          --sdl-license /opt/sdl3-mingw/share/licenses/SDL3/LICENSE.txt --version $V --out /tmp/dist \
          --dll-dir /opt/qt6-win/bin --dll-dir /opt/llvm-mingw/x86_64-w64-mingw32/bin --dll-dir /opt/sdl3-mingw/bin \
          --objdump /opt/llvm-mingw/bin/llvm-objdump --strip /opt/llvm-mingw/bin/llvm-strip | tee /tmp/package.txt
        cp /tmp/dist/DBZ-Studio-$V-Windows-x86_64.zip /tmp/package.txt /dist/'
}

for t in $targets; do "$t"; done
echo "== packages: $work/dist/studio-*"
ls -l "$work"/dist/studio-*
