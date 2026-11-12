#!/bin/sh
# fw_printenv from the pinned U-Boot tarball. No board patches: #64 owns the
# eMMC defconfig. A separate tree so this does not replace out/src/u-boot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"
mkdir -p "$ROOT/out/src" "$ROOT/out/build" "$ROOT/out/image"

stamp=$(hash_files "$PF_SRC_CACHE/uboot" "$ROOT/image/envtools-inner.sh")
stamp_id="$stamp $IMAGE_TAG $(image_stamp_suffix)"
built=$ROOT/out/build/envtools.built
if [ -f "$built" ] && [ "$(cat "$built")" = "$stamp_id" ] \
    && [ -f "$ROOT/out/image/fw_printenv" ]; then
    echo "image-envtools cached"
    exit 0
fi
rm -rf "$ROOT/out/src/u-boot-env" "$ROOT/out/src/u-boot-env.stamp" \
    "$ROOT/out/build/u-boot-env"
rm -f "$built"
extract_src uboot "$ROOT/out/src/u-boot-env"
image_docker sh image/envtools-inner.sh
sha256sum "$ROOT/out/image/fw_printenv"
printf '%s\n' "$stamp_id" > "$built"
echo "image-envtools ok"
