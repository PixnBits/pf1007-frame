#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"
mkdir -p "$ROOT/out/src" "$ROOT/out/build" "$ROOT/out/image"

_pin=$ROOT/image/uboot/boot0.sha256
if [ -L "$_pin" ]; then
    echo "boot0 pin: image/uboot/boot0.sha256 is a symlink" >&2
    exit 1
fi
if [ ! -f "$_pin" ] && [ "${PF_BOOT0_REPIN:-}" != 1 ]; then
    echo "boot0 pin: image/uboot/boot0.sha256 missing (PF_BOOT0_REPIN=1 prints a hash)" >&2
    exit 1
fi
if [ -f "$_pin" ]; then
    stamp=$(hash_files "$PF_SRC_CACHE/uboot" \
        "$ROOT/image/uboot/pf1007l-uboot.patch" \
        "$ROOT/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch" \
        "$ROOT/image/uboot/emmc.config" \
        "$ROOT/image/uboot/sd.config" \
        "$ROOT/image/uboot/sd-env-flags.h" \
        "$ROOT/image/uboot/emmc-bootcmd.txt" \
        "$ROOT/image/uboot/emmc-epoch.txt" \
        "$ROOT/image/uboot/emmc-env-flags.h" \
        "$_pin" \
        "$ROOT/image/uboot/check-emmc-config.sh" \
        "$ROOT/image/uboot/check-emmc-env.sh" \
        "$ROOT/image/uboot/check-emmc-spl.py" \
        "$ROOT/image/uboot/check-spl-mmc2-legacy.py" \
        "$ROOT/image/uboot/check-boot0-pin.sh" \
        "$ROOT/image/ubuild-inner.sh")
else
    stamp=$(hash_files "$PF_SRC_CACHE/uboot" \
        "$ROOT/image/uboot/pf1007l-uboot.patch" \
        "$ROOT/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch" \
        "$ROOT/image/uboot/emmc.config" \
        "$ROOT/image/uboot/sd.config" \
        "$ROOT/image/uboot/sd-env-flags.h" \
        "$ROOT/image/uboot/emmc-bootcmd.txt" \
        "$ROOT/image/uboot/emmc-epoch.txt" \
        "$ROOT/image/uboot/emmc-env-flags.h" \
        "$ROOT/image/uboot/check-emmc-config.sh" \
        "$ROOT/image/uboot/check-emmc-env.sh" \
        "$ROOT/image/uboot/check-emmc-spl.py" \
        "$ROOT/image/uboot/check-spl-mmc2-legacy.py" \
        "$ROOT/image/uboot/check-boot0-pin.sh" \
        "$ROOT/image/ubuild-inner.sh")
fi
stamp_id="$stamp $IMAGE_TAG $(image_stamp_suffix)"
built=$ROOT/out/build/uboot.built
if [ -f "$built" ] && [ "$(cat "$built")" = "$stamp_id" ] \
    && [ -f "$ROOT/out/image/u-boot-sunxi-with-spl.bin" ] \
    && [ -f "$ROOT/out/image/u-boot-emmc.bin" ]; then
    echo "image-uboot cached"
    exit 0
fi
rm -rf "$ROOT/out/src/u-boot" "$ROOT/out/src/u-boot.stamp" \
    "$ROOT/out/build/uboot" "$ROOT/out/build/uboot-emmc"
rm -f "$built"
extract_src uboot "$ROOT/out/src/u-boot"
image_docker env PF_BOOT0_REPIN="${PF_BOOT0_REPIN:-}" sh image/ubuild-inner.sh
sha256sum "$ROOT/out/image/u-boot-sunxi-with-spl.bin" \
    "$ROOT/out/image/u-boot-emmc.bin"
printf '%s\n' "$stamp_id" > "$built"
echo "image-uboot ok"
