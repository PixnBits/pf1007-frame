#!/bin/sh
# Release-pipeline pin. Read a verified u-boot-emmc.bin and write the raw
# 32-byte SHA-256. image-uboot writes that binary to out/image/u-boot-emmc.bin
# and check-emmc-spl.py verifies it. The installer copies this pin file. It
# does not hash the staged boot0 itself.
set -eu
umask 022
if [ $# -ne 2 ]; then
    echo "usage: pin-boot0.sh u-boot-emmc.bin boot0.sha256" >&2
    exit 2
fi
src=$1
dst=$2
if [ -L "$src" ] || [ ! -f "$src" ]; then
    echo "pin-boot0: need a regular file" >&2
    exit 1
fi
dir=$(dirname "$dst")
mkdir -p "$dir"
tmp=$(mktemp "$dir/boot0.sha256.XXXXXX")
python3 -c 'import hashlib, sys
digest = hashlib.sha256(open(sys.argv[1], "rb").read()).digest()
if len(digest) != 32:
    sys.exit(1)
open(sys.argv[2], "wb").write(digest)
' "$src" "$tmp"
mv "$tmp" "$dst"
