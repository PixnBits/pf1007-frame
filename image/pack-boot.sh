#!/bin/sh
# Assemble out/image/p1. SHA256SUMS is written last.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
OUT=$ROOT/out/image
for f in zImage sun8i-a33-pf1007-blindAM.dtb uInitrd \
    u-boot-sunxi-with-spl.bin fel-sdboot.sunxi \
    initramfs/pf1007-build; do
    if [ ! -f "$OUT/$f" ]; then
        echo "missing $OUT/$f" >&2
        exit 1
    fi
done
rm -rf "$OUT/p1"
mkdir -p "$OUT/p1/pfboot"
image_docker mkimage -A arm -O linux -T script -C none -n pf1007-sd \
    -d image/boot/boot.cmd out/image/p1/boot.scr
cp -f "$OUT/zImage" "$OUT/p1/zImage"
cp -f "$OUT/sun8i-a33-pf1007-blindAM.dtb" "$OUT/p1/sun8i-a33-pf1007-blindAM.dtb"
cp -f "$OUT/uInitrd" "$OUT/p1/uInitrd"
cp -f "$OUT/fel-sdboot.sunxi" "$OUT/p1/pfboot/fel-sdboot.sunxi"
cp -f "$OUT/u-boot-sunxi-with-spl.bin" "$OUT/p1/pfboot/u-boot-sunxi-with-spl.bin"
cp -f "$ROOT/image/boot/boot.cmd" "$OUT/p1/pfboot/boot.cmd"
cp -f "$OUT/initramfs/pf1007-build" "$OUT/p1/BUILDINFO"
(
    cd "$OUT/p1"
    find . -type f ! -name SHA256SUMS -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > SHA256SUMS
)
image_assert_no_firmware "$OUT"
image_assert_no_firmware_list "$OUT/initramfs/list.txt"
echo "image-boot p1 ready"
