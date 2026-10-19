#!/bin/sh
# Build the frame from two directory paths and compare pf1007-ui and pf1007-timeset.
# SOURCE_DATE_EPOCH is the source tree's last commit time, passed into both builds.
# A different commit time is a different binary. Two paths of one commit match.
# Prints the cross toolchain packages from the content-addressed image.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    EPOCH=$SOURCE_DATE_EPOCH
else
    EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
fi
DF="$ROOT/docker/frame.Dockerfile"
TAG=$(sha256sum "$DF" | awk '{print $1}')
IMAGE="pf1007-frame-build:$TAG"
BASE_ID=sha256:8b71d0ceb2d0301aec151513abaa3965c78cc64db55d7cb0673177cca1c4258d
BASE_TAG=pf1007-frame-base:8b71d0ceb2d0301aec151513abaa3965c78cc64db55d7cb0673177cca1c4258d
echo "frame image $IMAGE"
echo "SOURCE_DATE_EPOCH $EPOCH"
docker tag "$BASE_ID" "$BASE_TAG"
got=$(docker image inspect "$BASE_TAG" --format '{{.Id}}')
if [ "$got" != "$BASE_ID" ]; then
    echo "base image id is $got"
    exit 1
fi
docker build --network=none -t "$IMAGE" -f "$DF" "$ROOT/docker"
docker run --rm --network=none "$IMAGE" sh -c '
echo "gcc $(arm-linux-gnueabihf-gcc -dumpfullversion 2>/dev/null || arm-linux-gnueabihf-gcc -dumpversion)"
arm-linux-gnueabihf-gcc --version | head -1
arm-linux-gnueabihf-ld --version | head -1
dpkg-query -W gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf libc6-dev-armhf-cross cmake
'
BASE=$(mktemp -d)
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
echo "pf1007-ui $ui_a"
echo "pf1007-ui $ui_b"
echo "pf1007-timeset $ts_a"
echo "pf1007-timeset $ts_b"
if [ "$ui_a" != "$ui_b" ] || [ "$ts_a" != "$ts_b" ]; then
    echo "repro mismatch"
    exit 1
fi
echo "repro ok"
