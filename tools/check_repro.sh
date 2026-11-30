#!/bin/sh
# Build the frame from two directory paths and compare pf1007-ui, pf1007-prescale, and pf1007-timeset.
# SOURCE_DATE_EPOCH is the source tree's last commit time, passed into both builds.
# A different commit time is a different binary. Two paths of one commit match.
# Prints the cross toolchain packages from the content-addressed image.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
mode=${1:-}
if [ "$mode" = image ]; then
    if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
        EPOCH=$SOURCE_DATE_EPOCH
    else
        EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
    fi
    CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
    mkdir -p "$CACHE"
    BASE=$(mktemp -d)
    pf_tmp_register "$BASE"
    trap 'rm -rf "$BASE"' EXIT
    unset PF_BUILD_SHA PF_DEV_CONSOLE || true
    export SOURCE_DATE_EPOCH="$EPOCH" PF_SRC_CACHE="$CACHE" PF_NO_FIRMWARE=1
    for name in a b; do
        mkdir -p "$BASE/$name"
        tar -C "$ROOT" --exclude=out --exclude=.git -cf - . | tar -C "$BASE/$name" -xf -
        echo "build $BASE/$name"
        (cd "$BASE/$name" && make image-boot PF_NO_FIRMWARE=1)
        cp "$BASE/$name/out/image/p1/SHA256SUMS" "$BASE/sums-$name"
        rm -rf "$BASE/$name/out/src" "$BASE/$name/out/build"
    done
    echo "SHA256SUMS a"
    cat "$BASE/sums-a"
    echo "SHA256SUMS b"
    cat "$BASE/sums-b"
    if ! cmp -s "$BASE/sums-a" "$BASE/sums-b"; then
        echo "repro mismatch"
        exit 1
    fi
    echo "repro ok"
    exit 0
fi
if [ "$mode" = wifi ]; then
    if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
        EPOCH=$SOURCE_DATE_EPOCH
    else
        EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
    fi
    CACHE=${PF_SRC_CACHE:-$ROOT/out/src-cache}
    mkdir -p "$CACHE"
    # Copies drop .git, so the submodule gitdir is not usable there.
    # Fill the shared cache from this tree first. Each copy then builds
    # from aic8800.tar and does not fetch.
    (cd "$ROOT" && PF_SRC_CACHE="$CACHE" ./image/fetch.sh)
    BASE=$(mktemp -d)
    pf_tmp_register "$BASE"
    trap 'rm -rf "$BASE"' EXIT
    unset PF_BUILD_SHA PF_DEV_CONSOLE || true
    export SOURCE_DATE_EPOCH="$EPOCH" PF_SRC_CACHE="$CACHE" PF_NO_FIRMWARE=1
    for name in a b; do
        mkdir -p "$BASE/$name"
        tar -C "$ROOT" --exclude=out --exclude=.git -cf - . | tar -C "$BASE/$name" -xf -
        echo "build $BASE/$name"
        (cd "$BASE/$name" && make wifi-modules)
    done
    for ko in aic8800_bsp.ko aic8800_fdrv.ko; do
        ha=$(sha256sum "$BASE/a/out/image/modules/$ko" | awk '{print $1}')
        hb=$(sha256sum "$BASE/b/out/image/modules/$ko" | awk '{print $1}')
        echo "$ko $ha"
        echo "$ko $hb"
        if [ "$ha" != "$hb" ]; then
            echo "repro mismatch"
            exit 1
        fi
    done
    echo "repro ok"
    exit 0
fi
if [ -n "$mode" ]; then
    echo "usage: tools/check_repro.sh [image|wifi]" >&2
    exit 1
fi
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    EPOCH=$SOURCE_DATE_EPOCH
else
    EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
fi
DF="$ROOT/docker/frame.Dockerfile"
TAG=$(cat "$DF" "$ROOT/docker/snapshot.sources" | sha256sum | awk '{print $1}')
IMAGE="pf1007-frame-build:$TAG"
echo "frame image $IMAGE"
echo "SOURCE_DATE_EPOCH $EPOCH"
# Public inputs only (debian:bookworm by digest, snapshot.debian.org apt).
# Reuse the hash-tagged image when it is already local.
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    docker build -t "$IMAGE" -f "$DF" "$ROOT/docker"
fi
docker run --rm --network=none "$IMAGE" sh -c '
echo "gcc $(arm-linux-gnueabihf-gcc -dumpfullversion 2>/dev/null || arm-linux-gnueabihf-gcc -dumpversion)"
arm-linux-gnueabihf-gcc --version | head -1
arm-linux-gnueabihf-ld --version | head -1
dpkg-query -W gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf libc6-dev-armhf-cross cmake
'
BASE=$(mktemp -d)
pf_tmp_register "$BASE"
trap 'rm -rf "$BASE"' EXIT
for name in a b; do
    mkdir -p "$BASE/$name"
    tar -C "$ROOT" --exclude=out --exclude=.git -cf - . | tar -C "$BASE/$name" -xf -
    echo "build $BASE/$name"
    (cd "$BASE/$name" && SOURCE_DATE_EPOCH="$EPOCH" make frame)
done
ui_a=$(sha256sum "$BASE/a/out/frame/pf1007-ui" | awk '{print $1}')
ui_b=$(sha256sum "$BASE/b/out/frame/pf1007-ui" | awk '{print $1}')
ts_a=$(sha256sum "$BASE/a/out/frame/lib/pf1007/pf1007-timeset" | awk '{print $1}')
ts_b=$(sha256sum "$BASE/b/out/frame/lib/pf1007/pf1007-timeset" | awk '{print $1}')
ps_a=$(sha256sum "$BASE/a/out/frame/pf1007-prescale" | awk '{print $1}')
ps_b=$(sha256sum "$BASE/b/out/frame/pf1007-prescale" | awk '{print $1}')
echo "pf1007-ui $ui_a"
echo "pf1007-ui $ui_b"
echo "pf1007-prescale $ps_a"
echo "pf1007-prescale $ps_b"
echo "pf1007-timeset $ts_a"
echo "pf1007-timeset $ts_b"
if [ "$ui_a" != "$ui_b" ] || [ "$ts_a" != "$ts_b" ] || [ "$ps_a" != "$ps_b" ]; then
    echo "repro mismatch"
    exit 1
fi
echo "repro ok"
