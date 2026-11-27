#!/usr/bin/env bash
# Linux x86-64 package built on this machine, as the CI's "Linux package"
# job does (DEC-082): rootless Podman, Ubuntu 20.04 (glibc 2.31), GCC 13,
# SDL3 / Vulkan headers / glslang built from pinned sources, Zig and the
# controller database checked (minisign key, sha256). The versions are read
# from .github/workflows/build.yml so that both stay the same.
#
#   scripts/package_linux_local.sh WORKDIR
#
# WORKDIR (outside the repository) receives the committed tree of HEAD
# (git archive: uncommitted changes are not packaged), the downloads and
# dist/ with the .tar.gz, .deb and .rpm. Nothing is removed: run again in
# the same WORKDIR to reuse the image and the downloads.
set -euo pipefail

[ $# -eq 1 ] || { echo "usage: $0 WORKDIR" >&2; exit 2; }
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
work=$(realpath -m "$1")
case "$work/" in "$repo"/*) echo "WORKDIR must be outside the repository" >&2; exit 2 ;; esac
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

sha=$(git -C "$repo" rev-parse --short HEAD)
version="0.0.$(git -C "$repo" rev-list --count HEAD)+git$sha"
src="$work/src-$sha"
mkdir -p "$work/zig" "$src" "$work/dist"
git -C "$repo" archive --format=tar HEAD | tar -x -C "$src"
echo "== source: HEAD $sha ($version) in $src"
git -C "$repo" diff --quiet HEAD -- || echo "   (uncommitted changes are not in the package)"

# 1. Zig and the controller database, checked (as the CI's "zig" job)
podman run --rm -v "$work/zig:/zig" -w /zig \
    -e ZIG_VERSION="$ZIG_VERSION" -e ZIG_PUBKEY="$ZIG_PUBKEY" -e PAD_DB_COMMIT="$PAD_DB_COMMIT" \
    -e PAD_DB_SHA256="$PAD_DB_SHA256" -e PAD_DB_LICENSE_SHA256="$PAD_DB_LICENSE_SHA256" \
    docker.io/library/ubuntu:24.04 bash -euc '
    apt-get update -qq
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends minisign curl ca-certificates >/dev/null
    f="zig-x86_64-linux-${ZIG_VERSION}.tar.xz"
    [ -f "$f" ] || curl -fsSLo "$f" "https://ziglang.org/download/${ZIG_VERSION}/$f"
    [ -f "$f.minisig" ] || curl -fsSLo "$f.minisig" "https://ziglang.org/download/${ZIG_VERSION}/$f.minisig"
    minisign -Vm "$f" -P "$ZIG_PUBKEY"
    u="https://raw.githubusercontent.com/mdqinc/SDL_GameControllerDB/${PAD_DB_COMMIT}"
    mkdir -p padb
    [ -f padb/gamecontrollerdb.txt ] || curl -fsSLo padb/gamecontrollerdb.txt "$u/gamecontrollerdb.txt"
    [ -f padb/gamecontrollerdb.LICENSE.txt ] || curl -fsSLo padb/gamecontrollerdb.LICENSE.txt "$u/LICENSE"
    echo "${PAD_DB_SHA256}  padb/gamecontrollerdb.txt" | sha256sum -c
    echo "${PAD_DB_LICENSE_SHA256}  padb/gamecontrollerdb.LICENSE.txt" | sha256sum -c'

# 2. build image (cached by podman): the CI job's dependencies
image="ps2native-deck:sdl$SDL_VERSION-vk$VULKAN_HEADERS-gl$GLSLANG"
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
      libpulse-dev libasound2-dev libudev-dev libdbus-1-dev && \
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

# 3. build, package and the CI's checks
podman run --rm -v "$src:/src" -v "$work/zig:/zig:ro" -v "$work/dist:/dist" -w /src \
    -e VERSION="$version" "$image" bash -euc '
    CC=gcc-13 CXX=g++-13 cmake -S . -B build/deck -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS2_STATIC_CXX_RUNTIME=ON \
      -DCMAKE_PREFIX_PATH=/opt/sdl3 -DVulkan_INCLUDE_DIR=/opt/vkh/include \
      -DPS2_GLSLANG=/opt/glslang/bin/glslangValidator -DPython3_EXECUTABLE=/usr/bin/python3.9 >/dev/null
    cmake --build build/deck --parallel
    mkdir -p /tmp/zig && tar -xJf /zig/zig-x86_64-linux-*.tar.xz -C /tmp/zig --strip-components=1
    python3.9 -I scripts/package_steamdeck.py --build build/deck --out /tmp/dist --zig /tmp/zig --pad-db /zig/padb \
      --deb --rpm --version "$VERSION" | tee /tmp/package.txt
    grep -q "highest glibc symbol needed: 2\.\(2[0-9]\|3[01]\)$" /tmp/package.txt
    grep -q "libstdc++ needed: no" /tmp/package.txt
    XDG_DATA_HOME=/tmp/deck-data /tmp/dist/DBZ-Budokai-Native-Linux-x86_64/Lancer.sh --check-toolchain | tee /tmp/check.txt
    grep -q "compilateur: .*toolchain/zig/zig cc" /tmp/check.txt
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq /tmp/dist/dbz-budokai-native.deb >/dev/null
    XDG_DATA_HOME=/tmp/deb-data dbz-budokai-native --check-toolchain | tee /tmp/deb-check.txt
    grep -q "compilateur: .*toolchain/zig/zig cc" /tmp/deb-check.txt
    rpm -qip /tmp/dist/dbz-budokai-native.rpm >/dev/null
    ctest --test-dir build/deck -R "^launcher$|^unit$" --output-on-failure
    cp /tmp/dist/DBZ-Budokai-Native-Linux-x86_64.tar.gz /tmp/dist/dbz-budokai-native.deb /tmp/dist/dbz-budokai-native.rpm /dist/
    cp /tmp/package.txt /dist/package.txt'
echo "== package: $work/dist"
ls -l "$work/dist"
