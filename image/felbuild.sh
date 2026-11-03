#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"
mkdir -p "$ROOT/out/build/fel" "$ROOT/out/image" "$ROOT/out/src"
# U-Boot's mkimage is the fallback. A clean tree is enough; do not wipe one
# that image-uboot has already patched.
if [ ! -d "$ROOT/out/src/u-boot/tools" ]; then
    extract_src uboot "$ROOT/out/src/u-boot"
fi
image_docker sh image/felbuild-inner.sh
sha256sum "$ROOT/out/image/fel-sdboot.sunxi"
echo "image-felstub ok"
