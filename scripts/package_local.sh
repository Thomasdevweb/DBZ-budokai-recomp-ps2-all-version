#!/usr/bin/env bash
# FR : Fabrique les paquets Linux (dont AppImage) et Windows sur cette machine avec Podman.
# The two player packages built on this machine with rootless Podman, in
# place of the CI's "Linux package" and "Windows package" jobs (DEC-082,
# DEC-083; the GitHub workflow is disabled while the minutes quota is out).
#
#   scripts/package_local.sh WORKDIR [linux] [windows]   (default: both)
#
# linux:   Ubuntu 20.04 (glibc 2.31), GCC 13, SDL3 / Vulkan headers /
#          glslang from pinned sources: same steps and checks as the CI;
#          .tar.gz, .deb, .rpm and .AppImage (DEC-087).
# windows: cross-compiled in Ubuntu 24.04 with llvm-mingw (UCRT), the SDL3
#          MinGW development package, Vulkan-Headers + Vulkan-Loader built
#          from Khronos sources and SPIRV-Cross (Direct3D 11 shaders). Not
#          the CI's MSYS2 GCC, and never run here: no Windows.
# Zig (both archives, minisign key) and the controller database (sha256)
# are checked first. Versions shared with the CI are read from
# .github/workflows/build.yml; the Windows-only ones are pinned below.
#
# Version: X.Y.Z when HEAD carries the annotated tag vX.Y.Z (a release),
# otherwise 0.0.<commit count>+git<hash>. PS2_PKG_JOBS=N limits the
# compiler jobs in the containers (machines with little memory: WSL).
#
# WORKDIR (outside the repository) receives the committed tree of HEAD
# (git archive: uncommitted changes are not packaged), the downloads and
# dist/. Nothing is removed: run again in the same WORKDIR to reuse the
# images and the downloads.
set -euo pipefail

LLVM_MINGW_VERSION="20261117"
LLVM_MINGW_SHA256="e7a15a49a2ea95e9f3d8a9d0cfabe5052a4b10fb4777cc54de5a8c27b64bb701"
SDL_MINGW_SHA256="02371b31d336012a4c9cf047c0d228e4e579277bed6ae1092e4f042219092b08" # SDL3-devel-<SDL_VERSION>-mingw.tar.gz
SPIRV_CROSS="vulkan-sdk-1.3.296.0"

[ $# -ge 1 ] || { echo "usage: $0 WORKDIR [linux] [windows]" >&2; exit 2; }
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
work=$(realpath -m "$1"); shift
case "$work/" in "$repo"/*) echo "WORKDIR must be outside the repository" >&2; exit 2 ;; esac
targets="${*:-linux windows}"
for t in $targets; do case "$t" in linux|windows) ;; *) echo "unknown target $t" >&2; exit 2 ;; esac; done
command -v podman >/dev/null || { echo "podman not found" >&2; exit 2; }

wf="$repo/.github/workflows/build.yml"
val() { # first `NAME: "value"` of the workflow
    local v
    v=$(grep -m1 -E "^ +$1: \"" "$wf" | sed -E 's/^[^"]*"([^"]*)".*/\1/')
    [ -n "$v" ] || { echo "$1 not found in $wf" >&2; exit 2; }
    printf '%s' "$v"
}
ZIG_VERSION=$(val ZIG_VERSION); ZIG_PUBKEY=$(val ZIG_PUBKEY)
PAD_DB_COMMIT=$(val PAD_DB_COMMIT); PAD_DB_SHA256=$(val PAD_DB_SHA256)
PAD_DB_LICENSE_SHA256=$(val PAD_DB_LICENSE_SHA256)
SDL_VERSION=$(val SDL_VERSION); SDL_SHA256=$(val SDL_SHA256)
VULKAN_HEADERS=$(val VULKAN_HEADERS); GLSLANG=$(val GLSLANG)
APPIMAGE_RUNTIME=$(val APPIMAGE_RUNTIME); APPIMAGE_RUNTIME_SHA256=$(val APPIMAGE_RUNTIME_SHA256)

sha=$(git -C "$repo" rev-parse --short HEAD)
version="0.0.$(git -C "$repo" rev-list --count HEAD)+git$sha"
rtag=$(git -C "$repo" describe --exact-match --match 'v[0-9]*' HEAD 2>/dev/null || true)
[ -n "$rtag" ] && version="${rtag#v}"
jobs="${PS2_PKG_JOBS:-}"
src="$work/src-$sha"
mkdir -p "$work/zig" "$src" "$work/dist"
git -C "$repo" archive --format=tar HEAD | tar -x -C "$src"
echo "== source: HEAD $sha ($version) in $src; targets: $targets"
git -C "$repo" diff --quiet HEAD -- || echo "   (uncommitted changes are not in the packages)"

# 1. Zig and the controller database, checked (as the CI's "zig" job)
podman run --rm -v "$work/zig:/zig" -w /zig \
    -e ZIG_VERSION="$ZIG_VERSION" -e ZIG_PUBKEY="$ZIG_PUBKEY" -e PAD_DB_COMMIT="$PAD_DB_COMMIT" \
    -e PAD_DB_SHA256="$PAD_DB_SHA256" -e PAD_DB_LICENSE_SHA256="$PAD_DB_LICENSE_SHA256" \
    -e APPIMAGE_RUNTIME="$APPIMAGE_RUNTIME" -e APPIMAGE_RUNTIME_SHA256="$APPIMAGE_RUNTIME_SHA256" \
    docker.io/library/ubuntu:24.04 bash -euc '
    apt-get update -qq
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends minisign curl ca-certificates >/dev/null
    for f in "zig-x86_64-linux-${ZIG_VERSION}.tar.xz" "zig-x86_64-windows-${ZIG_VERSION}.zip"; do
        [ -f "$f" ] || curl -fsSLo "$f" "https://ziglang.org/download/${ZIG_VERSION}/$f"
        [ -f "$f.minisig" ] || curl -fsSLo "$f.minisig" "https://ziglang.org/download/${ZIG_VERSION}/$f.minisig"
        minisign -Vm "$f" -P "$ZIG_PUBKEY"
    done
    u="https://raw.githubusercontent.com/mdqinc/SDL_GameControllerDB/${PAD_DB_COMMIT}"
    mkdir -p padb
    [ -f padb/gamecontrollerdb.txt ] || curl -fsSLo padb/gamecontrollerdb.txt "$u/gamecontrollerdb.txt"
    [ -f padb/gamecontrollerdb.LICENSE.txt ] || curl -fsSLo padb/gamecontrollerdb.LICENSE.txt "$u/LICENSE"
    echo "${PAD_DB_SHA256}  padb/gamecontrollerdb.txt" | sha256sum -c
    echo "${PAD_DB_LICENSE_SHA256}  padb/gamecontrollerdb.LICENSE.txt" | sha256sum -c
    [ -f appimage-runtime-x86_64 ] || curl -fsSLo appimage-runtime-x86_64 \
        "https://github.com/AppImage/type2-runtime/releases/download/${APPIMAGE_RUNTIME}/runtime-x86_64"
    echo "${APPIMAGE_RUNTIME_SHA256}  appimage-runtime-x86_64" | sha256sum -c'

linux() {
    local image="ps2native-deck:sdl$SDL_VERSION-vk$VULKAN_HEADERS-gl$GLSLANG-sq"
    podman build -t "$image" -f - "$work/zig" <<EOF
FROM docker.io/library/ubuntu:20.04
RUN echo 'Acquire::Retries "5";' > /etc/apt/apt.conf.d/80-retries && apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends software-properties-common gpg-agent && \
    add-apt-repository -y ppa:ubuntu-toolchain-r/test && apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates git build-essential gcc-13 g++-13 ninja-build python3 python3-pip python3.9 curl xz-utils \
      libvulkan-dev binutils dpkg-dev rpm file pkg-config \
      libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxkbcommon-dev \
      libwayland-dev wayland-protocols libegl1-mesa-dev libgles2-mesa-dev libgl1-mesa-dev libdrm-dev libgbm-dev \
      libpulse-dev libasound2-dev libudev-dev libdbus-1-dev squashfs-tools && \
    python3 -m pip install --no-cache-dir "cmake==3.31.6"
RUN git clone --depth 1 --branch "$VULKAN_HEADERS" https://github.com/KhronosGroup/Vulkan-Headers.git /tmp/vkh-src && \
    cmake -S /tmp/vkh-src -B /tmp/vkh-build -G Ninja -DCMAKE_INSTALL_PREFIX=/opt/vkh && cmake --install /tmp/vkh-build
RUN git clone --depth 1 --branch "$GLSLANG" https://github.com/KhronosGroup/glslang.git /tmp/glslang-src && \
    CC=gcc-13 CXX=g++-13 cmake -S /tmp/glslang-src -B /tmp/glslang-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/opt/glslang -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DBUILD_SHARED_LIBS=OFF \
      -DPython3_EXECUTABLE=/usr/bin/python3.9 && \
    cmake --build /tmp/glslang-build --parallel && cmake --install /tmp/glslang-build
RUN f="SDL3-$SDL_VERSION.tar.gz" && \
    curl -fsSLo "/tmp/\$f" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/\$f" && \
    echo "$SDL_SHA256  /tmp/\$f" | sha256sum -c - && tar -xzf "/tmp/\$f" -C /tmp && \
    CC=gcc-13 CXX=g++-13 cmake -S "/tmp/SDL3-$SDL_VERSION" -B /tmp/sdl-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/opt/sdl3 -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF \
      -DSDL_EXAMPLES=OFF -DSDL_DEPS_SHARED=ON && \
    cmake --build /tmp/sdl-build --parallel && cmake --install /tmp/sdl-build
EOF
    mkdir -p "$work/dist/linux"
    podman run --rm -v "$src:/src" -v "$work/zig:/zig:ro" -v "$work/dist/linux:/dist" -w /src \
        -e VERSION="$version" ${jobs:+-e CMAKE_BUILD_PARALLEL_LEVEL=$jobs} "$image" bash -euc '
        CC=gcc-13 CXX=g++-13 cmake -S . -B build/deck -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS2_STATIC_CXX_RUNTIME=ON \
          -DCMAKE_PREFIX_PATH=/opt/sdl3 -DVulkan_INCLUDE_DIR=/opt/vkh/include \
          -DPS2_GLSLANG=/opt/glslang/bin/glslangValidator -DPython3_EXECUTABLE=/usr/bin/python3.9 >/dev/null
        cmake --build build/deck --parallel
        mkdir -p /tmp/zig && tar -xJf /zig/zig-x86_64-linux-*.tar.xz -C /tmp/zig --strip-components=1
        python3.9 -I scripts/package_steamdeck.py --build build/deck --out /tmp/dist --zig /tmp/zig --pad-db /zig/padb \
          --deb --rpm --appimage /zig/appimage-runtime-x86_64 --version "$VERSION" | tee /tmp/package.txt
        grep -q "highest glibc symbol needed: 2\.\(2[0-9]\|3[01]\)$" /tmp/package.txt
        grep -q "libstdc++ needed: no" /tmp/package.txt
        XDG_DATA_HOME=/tmp/deck-data /tmp/dist/DBZ-Budokai-Native-Linux-x86_64/Lancer.sh --check-toolchain | tee /tmp/check.txt
        grep -q "compilateur: .*toolchain/zig/zig cc" /tmp/check.txt
        DEBIAN_FRONTEND=noninteractive apt-get install -y -qq /tmp/dist/dbz-budokai-native.deb >/dev/null
        XDG_DATA_HOME=/tmp/deb-data dbz-budokai-native --check-toolchain | tee /tmp/deb-check.txt
        grep -q "compilateur: .*toolchain/zig/zig cc" /tmp/deb-check.txt
        rpm -qip /tmp/dist/dbz-budokai-native.rpm >/dev/null
        # no FUSE in the container: the AppImage runtime unpacks itself
        APPIMAGE_EXTRACT_AND_RUN=1 XDG_DATA_HOME=/tmp/ai-data /tmp/dist/DBZ-Budokai-Native-Linux-x86_64.AppImage --check-toolchain \
          | tee /tmp/ai-check.txt
        grep -q "compilateur: .*toolchain/zig/zig cc" /tmp/ai-check.txt
        ctest --test-dir build/deck -R "^launcher$|^unit$" --output-on-failure
        cp /tmp/dist/DBZ-Budokai-Native-Linux-x86_64.tar.gz /tmp/dist/dbz-budokai-native.deb \
           /tmp/dist/dbz-budokai-native.rpm /tmp/dist/DBZ-Budokai-Native-Linux-x86_64.AppImage /tmp/package.txt /dist/'
}

windows() {
    local image="ps2native-win:llvm$LLVM_MINGW_VERSION-sdl$SDL_VERSION-vk$VULKAN_HEADERS-$SPIRV_CROSS"
    local lm="llvm-mingw-$LLVM_MINGW_VERSION-ucrt-ubuntu-22.04-x86_64"
    podman build -t "$image" -f - "$work/zig" <<EOF
FROM docker.io/library/ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates curl xz-utils git ninja-build python3 python3-pip glslang-tools unzip build-essential && \
    python3 -m pip install --no-cache-dir --break-system-packages "cmake==3.31.6"
RUN curl -fsSLo /tmp/lm.tar.xz "https://github.com/mstorsjo/llvm-mingw/releases/download/$LLVM_MINGW_VERSION/$lm.tar.xz" && \
    echo "$LLVM_MINGW_SHA256  /tmp/lm.tar.xz" | sha256sum -c - && \
    tar -xJf /tmp/lm.tar.xz -C /opt && mv "/opt/$lm" /opt/llvm-mingw && rm /tmp/lm.tar.xz
RUN f="SDL3-devel-$SDL_VERSION-mingw.tar.gz" && \
    curl -fsSLo "/tmp/\$f" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/\$f" && \
    echo "$SDL_MINGW_SHA256  /tmp/\$f" | sha256sum -c - && tar -xzf "/tmp/\$f" -C /opt && \
    mv "/opt/SDL3-$SDL_VERSION/x86_64-w64-mingw32" /opt/sdl3-mingw
RUN git clone --depth 1 --branch "$SPIRV_CROSS" https://github.com/KhronosGroup/SPIRV-Cross.git /tmp/spvc && \
    cmake -S /tmp/spvc -B /tmp/spvc-b -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPIRV_CROSS_ENABLE_TESTS=OFF \
      -DSPIRV_CROSS_SHARED=OFF -DCMAKE_INSTALL_PREFIX=/opt/spirv-cross && \
    cmake --build /tmp/spvc-b --parallel && cmake --install /tmp/spvc-b
COPY llvm-mingw-x86_64.cmake /opt/llvm-mingw-x86_64.cmake
ENV LLVM_MINGW=/opt/llvm-mingw SDL3_MINGW=/opt/sdl3-mingw VULKAN_MINGW=/opt/vk-mingw
RUN git clone --depth 1 --branch "$VULKAN_HEADERS" https://github.com/KhronosGroup/Vulkan-Headers.git /tmp/vkh && \
    cmake -S /tmp/vkh -B /tmp/vkh-b -G Ninja -DVULKAN_HEADERS_ENABLE_MODULE=OFF -DCMAKE_INSTALL_PREFIX=/opt/vk-mingw && \
    cmake --install /tmp/vkh-b && \
    git clone --depth 1 --branch "$VULKAN_HEADERS" https://github.com/KhronosGroup/Vulkan-Loader.git /tmp/vkl && \
    cmake -S /tmp/vkl -B /tmp/vkl-b -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=OFF \
      -DCMAKE_TOOLCHAIN_FILE=/opt/llvm-mingw-x86_64.cmake -DVULKAN_HEADERS_INSTALL_DIR=/opt/vk-mingw \
      -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH \
      -DCMAKE_INSTALL_PREFIX=/opt/vk-mingw && \
    cmake --build /tmp/vkl-b --parallel && cmake --install /tmp/vkl-b
# package_windows.py runs objdump / strip (PE files) and copies the DLLs it
# finds in one folder (--prefix-bin)
RUN mkdir -p /opt/pe-tools /opt/win-dlls && \
    ln -s /opt/llvm-mingw/bin/llvm-objdump /opt/pe-tools/objdump && \
    ln -s /opt/llvm-mingw/bin/llvm-strip /opt/pe-tools/strip && \
    ln -s /opt/llvm-mingw/x86_64-w64-mingw32/bin/*.dll /opt/sdl3-mingw/bin/*.dll /opt/vk-mingw/bin/*.dll /opt/win-dlls/
EOF
    mkdir -p "$work/dist/windows"
    podman run --rm -v "$src:/src" -v "$work/zig:/zig:ro" -v "$work/dist/windows:/dist" -w /src "$image" bash -euc '
        cmake -S . -B build/win -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS2_STATIC_CXX_RUNTIME=ON \
          -DCMAKE_TOOLCHAIN_FILE=scripts/llvm-mingw-x86_64.cmake -DPS2_SPIRV_CROSS=/opt/spirv-cross/bin/spirv-cross \
          | grep -E "not built|not found: " || true
        cmake --build build/win --parallel --target ps2-launcher ps2-game ps2-recomp ps2-vurecomp ps2-launcher-tests
        test -f build/win/ps2-game.dll.a
        mkdir -p /tmp/zig-tmp && unzip -q /zig/zig-x86_64-windows-*.zip -d /tmp/zig-tmp && mv /tmp/zig-tmp/zig-x86_64-windows-* /tmp/zig
        PATH="/opt/pe-tools:$PATH" python3 -I scripts/package_windows.py --build build/win --out /tmp/dist --zig /tmp/zig \
          --pad-db /zig/padb --prefix-bin /opt/win-dlls --cross | tee /tmp/package.txt
        grep -q "programs: Lancer.exe, bin.ps2-game.exe, bin.ps2-recomp.exe, bin.ps2-vurecomp.exe$" /tmp/package.txt
        for e in /tmp/dist/DBZ-Budokai-Native-Windows-x86_64/Lancer.exe /tmp/dist/DBZ-Budokai-Native-Windows-x86_64/bin/ps2-game.exe; do
            echo "$e:"; /opt/llvm-mingw/bin/llvm-objdump -p "$e" | sed -n "s/.*DLL Name: //p" | grep -v "^api-ms-" | tr "\n" " "; echo
        done | tee -a /tmp/package.txt
        cp /tmp/dist/DBZ-Budokai-Native-Windows-x86_64.zip /tmp/package.txt /dist/'
}

for t in $targets; do
    [ "$t" = windows ] && cp "$repo/scripts/llvm-mingw-x86_64.cmake" "$work/zig/llvm-mingw-x86_64.cmake"
    "$t"
done
echo "== packages: $work/dist"
ls -l "$work/dist"/*
