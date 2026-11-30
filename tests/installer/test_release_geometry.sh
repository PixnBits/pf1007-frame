#!/bin/sh
# Release-card geometry is accepted. Unsafe and non-fresh shapes are not.
# Sizes are 1 KiB partition-table units: p1 65536, p2 1048576, p4 32768,
# disk 31166976, slot 3 empty. E-04 on the frame was resolve, not this table.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

[ "$PF_P1_SIZE" = $((65536 * 2)) ] || fail "p1 is not 65536 KiB"
[ "$PF_P2_SIZE" = $((1048576 * 2)) ] || fail "p2 is not 1048576 KiB"
[ "$PF_P4_SIZE" = $((32768 * 2)) ] || fail "p4 is not 32768 KiB"
[ "$PF_P1_START" = 2048 ] || fail "p1 start moved"
[ "$PF_P2_START" = $((PF_P1_START + PF_P1_SIZE)) ] || fail "p2 does not follow p1"
[ "$PF_P4_START" = $((PF_P2_START + PF_P2_SIZE)) ] || fail "p4 does not follow p2"
[ "$PF_P3_START" = $((PF_P4_START + PF_P4_SIZE)) ] || fail "p3 start is not after p4"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
img=$work/sd.img
# 31166976 KiB, sparse. Slot bytes are what the checker reads.
truncate -s $((31166976 * 1024)) "$img"
python3 - "$img" "$PF_P1_START" "$PF_P1_SIZE" "$PF_P2_START" "$PF_P2_SIZE" \
    "$PF_P4_START" "$PF_P4_SIZE" << 'PY'
import struct, sys
path, p1s, p1n, p2s, p2n, p4s, p4n = sys.argv[1:]
p1s, p1n, p2s, p2n, p4s, p4n = (int(x) for x in (p1s, p1n, p2s, p2n, p4s, p4n))
sec = bytearray(512)
sec[440:444] = bytes.fromhex("7100f150")
def ent(slot, start, size, ptype, boot):
    off = 446 + slot * 16
    sec[off] = boot
    sec[off + 4] = ptype
    struct.pack_into("<II", sec, off + 8, start, size)
ent(0, p1s, p1n, 0x83, 0x80)
ent(1, p2s, p2n, 0x83, 0)
ent(3, p4s, p4n, 0x0E, 0)
sec[510] = 0x55
sec[511] = 0xAA
with open(path, "r+b") as fh:
    fh.seek(0)
    fh.write(sec)
PY

mkdir -p "$work/p1/firstboot"
export PF_INSTALLER_ROOT=$ROOT/image/installer
export PF_P1=$work/p1
export PF_SD_DEV=$img
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"

st=0
pf_layout_ok_release || st=$?
[ "$st" = 0 ] || fail "release geometry was rejected ($st)"

python3 - "$img" << 'PY'
import sys
path = sys.argv[1]
with open(path, "r+b") as fh:
    fh.seek(440)
    fh.write(b"\x00\x00\x00\x00")
PY
st=0
pf_layout_ok_release || st=$?
[ "$st" = 1 ] || fail "bad label-id was accepted ($st)"

python3 - "$img" "$PF_P3_START" << 'PY'
import struct, sys
path, start = sys.argv[1], int(sys.argv[2]) + 100
with open(path, "r+b") as fh:
    fh.seek(440)
    fh.write(bytes.fromhex("7100f150"))
    # slot 2 at 446+32, start at entry+8
    fh.seek(446 + 32 + 8)
    fh.write(struct.pack("<II", start, 100))
PY
st=0
pf_layout_ok_release || st=$?
[ "$st" = 3 ] || fail "unexpected p3 was accepted ($st)"

python3 - "$img" << 'PY'
import sys
path = sys.argv[1]
with open(path, "r+b") as fh:
    fh.seek(446 + 32)
    fh.write(b"\x00" * 16)
PY
rm -rf "$work/p1/firstboot"
st=0
pf_layout_ok_release || st=$?
[ "$st" = 2 ] || fail "missing firstboot was accepted ($st)"

echo "test_release_geometry ok"
