#!/usr/bin/env bash
# FR : Ajoute le DBZ Launcher (Qt) aux paquets joueur Linux et Windows déjà fabriqués par package_local.sh.
# Adds the Qt 6 DBZ Launcher (DEC-093) to the player packages that
# scripts/package_local.sh made in the same WORKDIR, with rootless Podman:
#
#   scripts/package_launcher_qt.sh WORKDIR [linux] [windows]   (default: both)
#
# Qt comes from the images of scripts/package_studio.sh (Qt 6.8.3 compiled
# from its sources; run that script once first). OpenSSL (libcrypto: SHA-256
# and update signatures) is added on top: Ubuntu's libssl-dev for Linux,
# compiled from its sources with llvm-mingw for Windows.
# Output: WORKDIR/dist/launcher-qt/DBZ-Budokai-Native-Launcher-{Linux,Windows}-x86_64.{tar.gz,zip}.
# Test packages only: no .deb, .rpm or AppImage yet; the Windows package is
# never run here (no Windows).
set -euo pipefail

OPENSSL_VERSION="3.5.5"
QT_VERSION="6.8.3"
SDL_VERSION="3.2.26"
LLVM_MINGW_VERSION="20261117"

[ $# -ge 1 ] || { echo "usage: $0 WORKDIR [linux] [windows]" >&2; exit 2; }
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
work=$(realpath -m "$1"); shift
targets="${*:-linux windows}"
sha=$(git -C "$repo" rev-parse --short HEAD)
src="$work/src-launcher-$sha"
for t in $targets; do
    [ -f "$work/dist/$t/package.txt" ] || { echo "$work/dist/$t missing: run scripts/package_local.sh $work $t first" >&2; exit 2; }
done
mkdir -p "$src" && git -C "$repo" archive --format=tar HEAD | tar -x -C "$src"
git -C "$repo" diff --quiet HEAD -- || echo "   (uncommitted changes are not in the launcher)"
dl="$work/dl-launcher"; out="$work/dist/launcher-qt"
mkdir -p "$dl" "$out"

linux() {
    local image="dbzlauncher-linux:qt$QT_VERSION-sdl$SDL_VERSION"
    podman build -q -t "$image" -f - "$dl" <<EOF
FROM localhost/dbzstudio-linux:qt$QT_VERSION-sdl$SDL_VERSION
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends libssl-dev
EOF
    podman run --rm -v "$src:/src:ro" -v "$repo/scripts:/pkgscripts:ro" -v "$work/dist:/dist" -w /tmp "$image" bash -euc '
        cmake -S /src -B /tmp/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="/opt/qt6;/opt/sdl3" >/dev/null
        cmake --build /tmp/b --parallel --target dbz-launcher dbzlauncher-core-tests dbzlauncher-ui-tests >/dev/null
        export LD_LIBRARY_PATH=/opt/qt6/lib:/opt/sdl3/lib QT_QPA_PLATFORM=offscreen
        /tmp/b/launcher-qt/dbzlauncher-core-tests | tail -1
        /tmp/b/launcher-qt/dbzlauncher-ui-tests | tail -1
        unset LD_LIBRARY_PATH
        mkdir /tmp/p && tar -xzf /dist/linux/DBZ-Budokai-Native-Linux-x86_64.tar.gz -C /tmp/p
        d=$(ls -d /tmp/p/*); n=DBZ-Budokai-Native-Launcher-Linux-x86_64
        python3 -I /pkgscripts/package_launcher_qt.py linux --pkg "$d" --exe /tmp/b/dbz-launcher --qt /opt/qt6 \
          --qt-src /opt/qtbase-everywhere-src-'"$QT_VERSION"' --qt-version '"$QT_VERSION"' --extra-lib /opt/sdl3/lib \
          --openssl-license /usr/share/doc/libssl3/copyright --assets /src/launcher-qt/assets
        mv "$d" /tmp/p/$n
        tar -czf /dist/launcher-qt/$n.tar.gz -C /tmp/p $n'
    # a clean desktop system: the packaged launcher finds its engine and starts
    podman run --rm -v "$out:/out:ro" docker.io/library/ubuntu:22.04 bash -euc '
        apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
          libfontconfig1 libx11-6 libx11-xcb1 libxcb1 libxcb-render0 libxcb-shm0 binutils >/dev/null
        cd /tmp && tar -xzf /out/DBZ-Budokai-Native-Launcher-Linux-x86_64.tar.gz && d=/tmp/DBZ-Budokai-Native-Launcher-Linux-x86_64
        for f in $d/dbz-launcher $d/qt-plugins/*/*.so; do
            LD_LIBRARY_PATH=$d/lib ldd $f | grep "not found" && { echo "$f: library missing"; exit 1; } || true
        done
        # started for 10 s without a screen: it must find bin/, include/ and toolchain/zig of the package
        DBZ_LAUNCHER_DATA=/tmp/data QT_QPA_PLATFORM=offscreen timeout -k 3 10 $d/DBZ-Launcher.sh || true
        grep -rq "DBZ Launcher" /tmp/data || { echo "launcher did not start"; exit 1; }
        if grep -rE "outil manquant|en-têtes du moteur" /tmp/data; then exit 1; fi
        echo "clean Ubuntu 22.04: OK"'
}

windows() {
    local base="dbzstudio-win:qt$QT_VERSION-llvm$LLVM_MINGW_VERSION" image="dbzlauncher-win:qt$QT_VERSION-ossl$OPENSSL_VERSION"
    local t="openssl-$OPENSSL_VERSION.tar.gz" u="https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION"
    [ -f "$dl/$t" ] || curl -fsSLo "$dl/$t" "$u/$t"
    [ -f "$dl/$t.sha256" ] || curl -fsSLo "$dl/$t.sha256" "$u/$t.sha256"
    echo "$(awk '{print $1}' "$dl/$t.sha256")  $dl/$t" | sha256sum -c -
    podman build -q -t "$image" -f - "$dl" <<EOF
FROM localhost/$base
COPY $t /tmp/
RUN tar -xzf /tmp/$t -C /tmp && cd /tmp/openssl-$OPENSSL_VERSION && \
    PATH=/opt/llvm-mingw/bin:\$PATH ./Configure mingw64 shared no-tests no-docs no-apps no-legacy \
      --cross-compile-prefix=x86_64-w64-mingw32- --prefix=/opt/llvm-mingw/x86_64-w64-mingw32 --libdir=lib CC=clang && \
    PATH=/opt/llvm-mingw/bin:\$PATH make -j\$(nproc) build_libs && PATH=/opt/llvm-mingw/bin:\$PATH make install_dev install_runtime_libs && \
    cp LICENSE.txt /opt/openssl-LICENSE.txt && rm -rf /tmp/openssl-* /tmp/$t
EOF
    podman run --rm -v "$src:/src:ro" -v "$repo/scripts:/pkgscripts:ro" -v "$work/dist:/dist" -w /tmp \
        -e QT6_MINGW=/opt/qt6-win "$image" bash -euc '
        cmake -S /src -B /tmp/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=/src/scripts/llvm-mingw-x86_64.cmake \
          -DQT_HOST_PATH=/opt/qt6-host -DPS2_SPIRV_CROSS=/opt/spirv-cross/bin/spirv-cross >/dev/null
        cmake --build /tmp/b --parallel --target dbz-launcher >/dev/null
        mkdir /tmp/p && cd /tmp/p && python3 -I -c "import zipfile,sys; zipfile.ZipFile(sys.argv[1]).extractall(\".\")" \
          /dist/windows/DBZ-Budokai-Native-Windows-x86_64.zip
        d=$(ls -d /tmp/p/*); n=DBZ-Budokai-Native-Launcher-Windows-x86_64
        python3 -I /pkgscripts/package_launcher_qt.py windows --pkg "$d" --exe /tmp/b/dbz-launcher.exe --qt /opt/qt6-win \
          --qt-src /opt/qtbase-everywhere-src-'"$QT_VERSION"' --qt-version '"$QT_VERSION"' \
          --openssl-license /opt/openssl-LICENSE.txt --assets /src/launcher-qt/assets \
          --dll-dir /opt/qt6-win/bin --dll-dir /opt/llvm-mingw/x86_64-w64-mingw32/bin --dll-dir /opt/sdl3-mingw/bin \
          --objdump /opt/llvm-mingw/bin/llvm-objdump --strip /opt/llvm-mingw/bin/llvm-strip
        mv "$d" /tmp/p/$n
        cd /tmp/p && python3 -I -c "
import os, sys, zipfile
n = sys.argv[1]
with zipfile.ZipFile(sys.argv[2], \"w\", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for r, _, fs in os.walk(n):
        for f in sorted(fs):
            z.write(os.path.join(r, f))
" $n /dist/launcher-qt/$n.zip'
}

for t in $targets; do "$t"; done
(cd "$out" && sha256sum DBZ-Budokai-Native-Launcher-* > SHA256SUMS.txt && cat SHA256SUMS.txt)
