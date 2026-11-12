#!/bin/sh
# Update code must not open or discard a block device. fw_env.config names
# only the eMMC user-area environment copies.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
bad=0

hit=$(grep -RInE '/dev/mmcblk|BLKDISCARD|BLKZEROOUT|\<O_DIRECT\>|\<ioctl\>' \
    src/update tools/update --include='*.c' --include='*.h' || true)
if [ -n "$hit" ]; then
    printf '%s\n' "$hit" >&2
    bad=1
fi

cfg=image/update/fw_env.config
if [ ! -f "$cfg" ]; then
    echo "missing $cfg" >&2
    exit 1
fi
if grep -E 'mmcblk' "$cfg" | grep -v 'mmcblk2'; then
    echo "fw_env.config names a device other than mmcblk2" >&2
    bad=1
fi
hex=$(grep -oE '0x[0-9A-Fa-f]+' "$cfg" | LC_ALL=C sort -u)
want=$(printf '%s\n' 0x8000 0xF0000 0xF8000 | LC_ALL=C sort)
if [ "$hex" != "$want" ]; then
    echo "fw_env.config hex values are not only 0xF0000, 0xF8000, and 0x8000" >&2
    printf '%s\n' "$hex" >&2
    bad=1
fi
lines=$(grep -vE '^[[:space:]]*(#|$)' "$cfg" | LC_ALL=C sort)
need=$(printf '%s\n' '/dev/mmcblk2 0xF0000 0x8000' '/dev/mmcblk2 0xF8000 0x8000' | LC_ALL=C sort)
if [ "$lines" != "$need" ]; then
    echo "fw_env.config device lines are not the two eMMC copies" >&2
    printf '%s\n' "$lines" >&2
    bad=1
fi

if [ "$bad" != 0 ]; then
    exit 1
fi
echo "test_static_no_blockwrite ok"
