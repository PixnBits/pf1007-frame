#!/bin/sh
# Build the vendored Mbed TLS 3.6.7 static libraries.
# Usage: tools/build_mbedtls.sh native|testsrv|armhf
# native and armhf use the client-only config (src/net/pf_mbedtls_config.h).
# testsrv is the same config plus MBEDTLS_SSL_SRV_C, MBEDTLS_PK_WRITE_C,
# and MBEDTLS_PEM_WRITE_C, for the host test binary's mock HTTPS server
# and the in-process update-key test. It is not the frame image.
# The tarball is third_party/mbedtls/mbedtls-3.6.7.tar.bz2.
# Nothing here downloads, and nothing touches a device.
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

TGZ="$ROOT/third_party/mbedtls/mbedtls-3.6.7.tar.bz2"
SHA=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
PREFIX="$ROOT/out/mbedtls/$MODE"
SRC="$ROOT/out/mbedtls/src"
BUILD="$ROOT/out/mbedtls/build-$MODE"

case "$MODE" in
native|armhf)
    CONFIG="$ROOT/src/net/pf_mbedtls_config.h"
    ;;
testsrv)
    CONFIG="$ROOT/tests/pf_mbedtls_srv_config.h"
    ;;
*)
    echo "usage: tools/build_mbedtls.sh native|testsrv|armhf" >&2
    exit 1
    ;;
esac

if [ ! -f "$TGZ" ]; then
    echo "missing $TGZ" >&2
    exit 1
fi
got=$(sha256sum "$TGZ" | awk '{print $1}')
if [ "$got" != "$SHA" ]; then
    echo "mbedtls sha256 mismatch: $got" >&2
    exit 1
fi

cfg_sha=$(sha256sum "$CONFIG" | awk '{print $1}')
client_sha=$(sha256sum "$ROOT/src/net/pf_mbedtls_config.h" | awk '{print $1}')
abi=""
if [ "$MODE" = "armhf" ]; then
    abi=" time64-offset64"
fi
stamp_body="$cfg_sha $client_sha $SHA $SOURCE_DATE_EPOCH$abi"
stamp="$PREFIX/stamp"
if [ -f "$PREFIX/lib/libmbedtls.a" ] && [ -f "$PREFIX/lib/libmbedx509.a" ] && \
   [ -f "$PREFIX/lib/libmbedcrypto.a" ] && [ -f "$stamp" ] && \
   [ "$(cat "$stamp")" = "$stamp_body" ]; then
    exit 0
fi

mkdir -p "$ROOT/out/mbedtls"
if [ ! -f "$SRC/CMakeLists.txt" ]; then
    rm -rf "$SRC"
    python3 - "$TGZ" "$ROOT/out/mbedtls" <<'PY'
import bz2, sys, tarfile
src, dest = sys.argv[1], sys.argv[2]
with bz2.open(src, "rb") as raw, tarfile.open(fileobj=raw, mode="r:") as tf:
    if hasattr(tarfile, "data_filter"):
        tf.extractall(dest, filter="data")
    else:
        tf.extractall(dest)
PY
    mv "$ROOT/out/mbedtls/mbedtls-3.6.7" "$SRC"
fi

PREFIX_MAP="-ffile-prefix-map=${ROOT}=. -fdebug-prefix-map=${ROOT}=. -ffile-prefix-map=${SRC}=mbedtls -fdebug-prefix-map=${SRC}=mbedtls -fno-record-gcc-switches -frandom-seed=pf1007"
rm -rf "$BUILD"
mkdir -p "$BUILD"

if [ "$MODE" = "armhf" ]; then
    CC=${CC:-arm-linux-gnueabihf-gcc}
    cmake -S "$SRC" -B "$BUILD" \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_SYSTEM_NAME=Linux \
        -DCMAKE_SYSTEM_PROCESSOR=arm \
        -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_C_FLAGS="-O2 -mfpu=neon -mfloat-abi=hard -D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64 ${PREFIX_MAP}" \
        -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
        -DMBEDTLS_CONFIG_FILE="$CONFIG" \
        -DENABLE_PROGRAMS=OFF \
        -DENABLE_TESTING=OFF \
        -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
        -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
        -DGEN_FILES=OFF
else
    cmake -S "$SRC" -B "$BUILD" \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS="-O2 ${PREFIX_MAP}" \
        -DMBEDTLS_CONFIG_FILE="$CONFIG" \
        -DENABLE_PROGRAMS=OFF \
        -DENABLE_TESTING=OFF \
        -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
        -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
        -DGEN_FILES=OFF
fi

cmake --build "$BUILD" --parallel
cmake --install "$BUILD"
test -f "$PREFIX/lib/libmbedtls.a"
test -f "$PREFIX/lib/libmbedx509.a"
test -f "$PREFIX/lib/libmbedcrypto.a"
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
    AR_BIN=${AR:-arm-linux-gnueabihf-ar}
else
    AR_BIN=${AR:-ar}
fi
repack_archive "$AR_BIN" "$PREFIX/lib/libmbedtls.a"
repack_archive "$AR_BIN" "$PREFIX/lib/libmbedx509.a"
repack_archive "$AR_BIN" "$PREFIX/lib/libmbedcrypto.a"
printf '%s\n' "$stamp_body" > "$stamp"
echo "mbedtls $MODE -> $PREFIX/lib/libmbedtls.a"
