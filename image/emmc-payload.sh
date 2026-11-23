#!/bin/sh
# Stage release files the installer copies onto eMMC p1.
# Does not fetch, start docker, or write a block device.
# Missing inputs fail closed. The installer is the write path.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
SRC=${PF_EMMC_PAYLOAD_DIR:-${PF_GEN_OUT:-$ROOT/out/image}/p1}
DEST=${PF_EMMC_PAYLOAD_OUT:-${PF_GEN_OUT:-$ROOT/out/image}/emmc-payload}
missing=0
for f in zImage sun8i-a33-pf1007-emmc.dtb uInitrd boot-emmc.scr VERSION u-boot-emmc.bin; do
    if [ ! -f "$SRC/$f" ]; then
        echo "emmc-payload: missing $f" >&2
        missing=1
    fi
done
if [ ! -d "$SRC/firmware" ]; then
    echo "emmc-payload: missing firmware/" >&2
    missing=1
fi
if [ "$missing" = 1 ]; then
    echo "emmc-payload: release inputs are not in the payload directory" >&2
    exit 1
fi
mkdir -p "$DEST/firmware"
for f in zImage sun8i-a33-pf1007-emmc.dtb uInitrd VERSION u-boot-emmc.bin; do
    cp "$SRC/$f" "$DEST/$f"
done
# eMMC /boot.scr is the slot script. The SD one-shot stays on SRC/boot.scr.
cp "$SRC/boot-emmc.scr" "$DEST/boot.scr"
"$ROOT/image/pin-boot0.sh" "$DEST/u-boot-emmc.bin" "$DEST/boot0.sha256"
find "$SRC/firmware" -type f | sort | while IFS= read -r src; do
    rel=${src#"$SRC/firmware/"}
    mkdir -p "$DEST/firmware/$(dirname "$rel")"
    cp "$src" "$DEST/firmware/$rel"
done
echo "emmc-payload: staged"
