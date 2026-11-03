#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"
mkdir -p "$ROOT/out/src" "$ROOT/out/build" "$ROOT/out/image"

stamp=$(hash_files "$PF_SRC_CACHE/uboot" \
    "$ROOT/image/uboot/pf1007l-uboot.patch" \
    "$ROOT/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch")
stamp_id="$stamp $IMAGE_TAG $(image_stamp_suffix)"
built=$ROOT/out/build/uboot.built
if [ -f "$built" ] && [ "$(cat "$built")" = "$stamp_id" ] \
    && [ -f "$ROOT/out/image/u-boot-sunxi-with-spl.bin" ]; then
    echo "image-uboot cached"
    exit 0
fi
rm -rf "$ROOT/out/src/u-boot" "$ROOT/out/src/u-boot.stamp" "$ROOT/out/build/uboot"
rm -f "$built"
extract_src uboot "$ROOT/out/src/u-boot"
image_docker sh image/ubuild-inner.sh
sha256sum "$ROOT/out/image/u-boot-sunxi-with-spl.bin"
printf '%s\n' "$stamp_id" > "$built"
echo "image-uboot ok"
