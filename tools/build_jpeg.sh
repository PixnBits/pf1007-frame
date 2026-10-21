#!/bin/sh
# Build the vendored libjpeg-turbo 3.2.0 static library.
# Usage: tools/build_jpeg.sh native|armhf|sim
# The tarball is third_party/libjpeg-turbo/libjpeg-turbo-3.2.0.tar.gz.
# `sim` is the same SIMD-off build as `native`, written to out/libjpeg/sim
# and stamped with this process's libc. The simulator image rebuilds it
# when the stamp does not match, so a host library is not linked into
# an older container. Nothing here touches a device.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
MODE=${1:-native}
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
fi
export SOURCE_DATE_EPOCH
export ZERO_AR_DATE=1
export LC_ALL=C
umask 022
BUILD_STAMP=$(date -u -d "@${SOURCE_DATE_EPOCH}" +%Y%m%d 2>/dev/null || echo 20200101)
PREFIX_MAP="-ffile-prefix-map=${ROOT}=. -fdebug-prefix-map=${ROOT}=. -fno-record-gcc-switches -frandom-seed=pf1007"
TGZ="$ROOT/third_party/libjpeg-turbo/libjpeg-turbo-3.2.0.tar.gz"
SHA=6f30092cef9fb839779646608f4ee14ae3cbac989c47fa05e841b0841f09878e
PREFIX="$ROOT/out/libjpeg/$MODE"
SRC="$ROOT/out/libjpeg/src"
BUILD="$ROOT/out/libjpeg/build-$MODE"

if [ ! -f "$TGZ" ]; then
    echo "missing $TGZ" >&2
    exit 1
fi
got=$(sha256sum "$TGZ" | awk '{print $1}')
if [ "$got" != "$SHA" ]; then
    echo "libjpeg-turbo sha256 mismatch: $got" >&2
    exit 1
fi

if [ "$MODE" = "armhf" ]; then
    # FILE and time ABIs must match the frame objects. A missing stamp rebuilds.
    stamp="$PREFIX/flagstamp"
    if [ -f "$PREFIX/lib/libjpeg.a" ] && [ -f "$stamp" ] && \
       [ "$(cat "$stamp")" = "time64-offset64" ]; then
        exit 0
    fi
elif [ -f "$PREFIX/lib/libjpeg.a" ]; then
    if [ "$MODE" != "sim" ]; then
        exit 0
    fi
    stamp="$PREFIX/built-with-libc"
    cur=$(ldd --version 2>/dev/null | head -1 || true)
    if [ -f "$stamp" ] && [ "$(cat "$stamp")" = "$cur" ]; then
        exit 0
    fi
fi

mkdir -p "$ROOT/out/libjpeg"
if [ ! -f "$SRC/CMakeLists.txt" ]; then
    rm -rf "$SRC"
    tar -xzf "$TGZ" -C "$ROOT/out/libjpeg"
    mv "$ROOT/out/libjpeg/libjpeg-turbo-3.2.0" "$SRC"
fi

rm -rf "$BUILD"
mkdir -p "$BUILD"
cd "$BUILD"

if [ "$MODE" = "armhf" ]; then
    CC=${CC:-arm-linux-gnueabihf-gcc}
    cmake "$SRC" \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_SYSTEM_NAME=Linux \
        -DCMAKE_SYSTEM_PROCESSOR=arm \
        -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_C_FLAGS="-mfpu=neon -mfloat-abi=hard -O2 -D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64 ${PREFIX_MAP}" \
        -DBUILD="${BUILD_STAMP}" \
        -DENABLE_SHARED=OFF \
        -DENABLE_STATIC=ON \
        -DWITH_SIMD=ON \
        -DWITH_TURBOJPEG=OFF \
        -DWITH_TOOLS=OFF \
        -DWITH_TESTS=OFF
else
    # native and sim. Host tests do not need SIMD. nasm is not required.
    cmake "$SRC" \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS="${PREFIX_MAP}" \
        -DBUILD="${BUILD_STAMP}" \
        -DENABLE_SHARED=OFF \
        -DENABLE_STATIC=ON \
        -DWITH_SIMD=OFF \
        -DWITH_TURBOJPEG=OFF \
        -DWITH_TOOLS=OFF \
        -DWITH_TESTS=OFF
fi

cmake --build . --parallel
cmake --install .
test -f "$PREFIX/lib/libjpeg.a"
# Parallel cmake appends archive members as objects finish. Repack in a
# fixed order with deterministic metadata so two clean builds match.
repack_archive() {
    ar_bin=$1
    lib=$2
    tmp=$(mktemp -d)
    dups=$("$ar_bin" t "$lib" | LC_ALL=C sort | LC_ALL=C uniq -d || true)
    if [ -n "$dups" ]; then
        echo "archive has duplicate members: $lib" >&2
        printf '%s\n' "$dups" >&2
        rm -rf "$tmp"
        exit 1
    fi
    (
        cd "$tmp"
        "$ar_bin" x "$lib"
        # shellcheck disable=SC2046
        "$ar_bin" rcsD new.a $(LC_ALL=C ls -1 | LC_ALL=C sort)
    )
    mv "$tmp/new.a" "$lib"
    rm -rf "$tmp"
}
if [ "$MODE" = "armhf" ]; then
    repack_archive "${AR:-arm-linux-gnueabihf-ar}" "$PREFIX/lib/libjpeg.a"
else
    repack_archive "${AR:-ar}" "$PREFIX/lib/libjpeg.a"
fi
if [ "$MODE" = "sim" ]; then
    ldd --version 2>/dev/null | head -1 > "$PREFIX/built-with-libc" || true
fi
if [ "$MODE" = "armhf" ]; then
    printf '%s\n' "time64-offset64" > "$PREFIX/flagstamp"
fi
echo "jpeg $MODE -> $PREFIX/lib/libjpeg.a"
