#!/bin/sh
# Assemble the boot partition under PF_GEN_OUT (out/image, or
# out/image-devconsole when the dev console is on). SHA256SUMS is written last.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
# Kernel, U-Boot, and the FEL stub do not depend on the dev console. The
# initramfs and the boot partition do, and those follow PF_GEN_OUT.
BIN=$ROOT/out/image
OUT=$PF_GEN_OUT
for f in zImage sun8i-a33-pf1007-blindAM.dtb \
    u-boot-sunxi-with-spl.bin fel-sdboot.sunxi; do
    if [ ! -f "$BIN/$f" ]; then
        echo "missing $BIN/$f" >&2
        exit 1
    fi
done
for f in uInitrd initramfs/pf1007-build; do
    if [ ! -f "$OUT/$f" ]; then
        echo "missing $OUT/$f" >&2
        exit 1
    fi
done
rm -rf "$OUT/p1"
mkdir -p "$OUT/p1/pfboot"
image_docker mkimage -A arm -O linux -T script -C none -n pf1007-sd \
    -d image/boot/boot.cmd "$PF_GEN_REL/p1/boot.scr"
cp -f "$BIN/zImage" "$OUT/p1/zImage"
cp -f "$BIN/sun8i-a33-pf1007-blindAM.dtb" "$OUT/p1/sun8i-a33-pf1007-blindAM.dtb"
cp -f "$OUT/uInitrd" "$OUT/p1/uInitrd"
cp -f "$BIN/fel-sdboot.sunxi" "$OUT/p1/pfboot/fel-sdboot.sunxi"
cp -f "$BIN/u-boot-sunxi-with-spl.bin" "$OUT/p1/pfboot/u-boot-sunxi-with-spl.bin"
cp -f "$ROOT/image/boot/boot.cmd" "$OUT/p1/pfboot/boot.cmd"
cp -f "$OUT/initramfs/pf1007-build" "$OUT/p1/BUILDINFO"
image_install_dev_firmware "$OUT"
(
    cd "$OUT/p1"
    find . -type f ! -name SHA256SUMS -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > SHA256SUMS
)
image_assert_no_firmware "$BIN" 0
if [ "$OUT" != "$BIN" ]; then
    image_assert_no_firmware "$OUT" 0
fi
image_assert_no_firmware_list "$OUT/initramfs/list.txt"
if [ -z "${PF_FIRMWARE_DIR:-}" ]; then
    image_assert_release_manifest "$OUT"
    if [ "$OUT" != "$BIN" ]; then
        image_assert_release_manifest "$BIN"
    fi
fi
echo "image-boot p1 ready"
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    image_dev_console_banner
fi
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    image_firmware_banner
fi
