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
# mutation-anchor: boot0-payload-pin
# The pin is an external file. Hashing u-boot-emmc.bin in this run is not a pin.
_pin=${PF_BOOT0_PIN:-$ROOT/image/uboot/boot0.sha256}
if [ -L "$_pin" ] || [ ! -f "$_pin" ]; then
    echo "emmc-payload: boot0 pin missing" >&2
    rm -f "$DEST/boot0.sha256"
    exit 1
fi
if ! python3 - "$_pin" "$SRC/u-boot-emmc.bin" "$DEST/u-boot-emmc.bin" "$DEST/boot0.sha256" "$SRC/boot0.sha256" << 'PY'
import hashlib, re, sys
pin_path, src, dest, dest_pin, src_pin = sys.argv[1:]
raw = open(pin_path, "rb").read()
if len(raw) == 32:
    pin = raw
else:
    text = raw.decode("ascii", "replace")
    text = re.sub(r"\s+", "", text)
    if not re.fullmatch(r"[0-9a-fA-F]{64}", text):
        sys.exit(1)
    pin = bytes.fromhex(text)

def digest(path):
    return hashlib.sha256(open(path, "rb").read()).digest()

if pin != digest(src) or pin != digest(dest):
    sys.exit(1)
for path in (dest_pin, src_pin):
    open(path, "wb").write(pin)
PY
then
    echo "emmc-payload: u-boot-emmc.bin does not match the external pin" >&2
    rm -f "$DEST/boot0.sha256" "$SRC/boot0.sha256"
    exit 1
fi
# mutation-anchor: boot0-payload-pin-end
find "$SRC/firmware" -type f | sort | while IFS= read -r src; do
    rel=${src#"$SRC/firmware/"}
    mkdir -p "$DEST/firmware/$(dirname "$rel")"
    cp "$src" "$DEST/firmware/$rel"
done
echo "emmc-payload: staged"
