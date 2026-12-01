#!/bin/sh
# PFREPORT ships uboot.env inside a file-backed FAT16 image.
# No loop device and no block device. measure-sd-env.sh sees a directory.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
if ! grep -q 'image/pack-p4-fat.sh' "$ROOT/image/mk-sd-image.sh"; then
    echo "test_sd_env_fat_image: mk-sd-image.sh does not call pack-p4-fat.sh" >&2
    exit 1
fi
make -C "$ROOT" -s out/host/mkfat16 >/dev/null
MK=$ROOT/out/host/mkfat16
d=$(mktemp -d)
pf_tmp_register "$d"
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/a" "$d/b" "$d/tree"
# Fixture stands in for out/image/sd-uboot-initial-env. It includes
# bootcmd because the packer checks that the compiled-default text has
# one. The packed file is not the source of bootcmd.
printf '%s\n' \
    'bootcmd=run distro_bootcmd' \
    'bootdelay=-2' \
    'distro_bootcmd=for target in ${boot_targets}; do run bootcmd_${target}; done' \
    > "$d/initial.env"
"$ROOT/image/pack-p4-fat.sh" "$MK" "$d/a.img" "$d/a" "$d/initial.env"
"$ROOT/image/pack-p4-fat.sh" "$MK" "$d/b.img" "$d/b" "$d/initial.env"
cmp "$d/a.img" "$d/b.img"
cmp "$d/a/uboot.env" "$d/b/uboot.env"
python3 - "$d/a.img" "$d/a/uboot.env" "$d/tree" << 'PY'
import os
import sys
import zlib

img_path, env_path, tree = sys.argv[1:4]


def fail(msg):
    sys.stderr.write("test_sd_env_fat_image: %s\n" % msg)
    sys.exit(1)


def u16(buf, off):
    return buf[off] | (buf[off + 1] << 8)


def u32(buf, off):
    return (
        buf[off]
        | (buf[off + 1] << 8)
        | (buf[off + 2] << 16)
        | (buf[off + 3] << 24)
    )


img = open(img_path, "rb").read()
if img[510:512] != b"\x55\xaa":
    fail("missing FAT boot signature")
bps = u16(img, 11)
spc = img[13]
reserved = u16(img, 14)
nfats = img[16]
root_ent = u16(img, 17)
fat_sz = u16(img, 22)
if bps != 512 or spc == 0 or nfats != 2 or root_ent == 0 or fat_sz == 0:
    fail("unexpected BPB")
root_secs = (root_ent * 32 + bps - 1) // bps
first_data = reserved + nfats * fat_sz + root_secs
root_off = (reserved + nfats * fat_sz) * bps
fat_off = reserved * bps


def fat_next(clus):
    return u16(img, fat_off + clus * 2)


def read_chain(first, size):
    out = bytearray()
    clus = first
    seen = 0
    while len(out) < size:
        if clus < 2 or clus >= 0xFFF8:
            fail("bad cluster %s" % clus)
        off = (first_data + (clus - 2) * spc) * bps
        chunk = img[off : off + spc * bps]
        if len(chunk) != spc * bps:
            fail("short cluster")
        need = size - len(out)
        out += chunk[:need]
        nxt = fat_next(clus)
        if len(out) >= size:
            if nxt < 0xFFF8:
                fail("file chain did not end")
            break
        clus = nxt
        seen += 1
        if seen > root_ent + fat_sz:
            fail("cluster cycle")
    return bytes(out)


def lfn_name(entries):
    # Entries were stored highest sequence first. Sort by sequence.
    ordered = sorted(entries, key=lambda ent: ent[0] & 0x1F)
    chars = []
    pos = (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30)
    for ent in ordered:
        for at in pos:
            unit = ent[at] | (ent[at + 1] << 8)
            if unit == 0x0000:
                return "".join(chars)
            if unit == 0xFFFF:
                continue
            chars.append(chr(unit))
    return "".join(chars)


files = {}
pending = []
for index in range(root_ent):
    ent = img[root_off + index * 32 : root_off + index * 32 + 32]
    if len(ent) != 32:
        fail("short root")
    if ent[0] == 0x00:
        break
    if ent[0] == 0xE5:
        pending = []
        continue
    if ent[11] == 0x0F:
        pending.append(ent)
        continue
    if ent[11] & 0x08:
        pending = []
        continue
    if any(ent[12:26]):
        fail("directory time is not zero for %r" % ent[0:11])
    name = lfn_name(pending) if pending else ""
    pending = []
    short = ent[0:11]
    first = u16(ent, 26)
    size = u32(ent, 28)
    files[name] = (short, size, first)

want_note = b"PF1007 report will appear here after first boot.\n"
if "README.TXT" not in files:
    fail("README.TXT missing from FAT root: %s" % sorted(files))
short, size, first = files["README.TXT"]
if short != b"README  TXT":
    fail("README short name %r" % short)
note = read_chain(first, size)
if note != want_note:
    fail("README.TXT bytes")

if "uboot.env" not in files:
    fail("uboot.env missing from FAT root: %s" % sorted(files))
short, size, first = files["uboot.env"]
if short != b"UBOOT   ENV":
    fail("uboot.env short name %r" % short)
if size != 65536:
    fail("uboot.env size %s" % size)
got = read_chain(first, size)
want = open(env_path, "rb").read()
if got != want:
    fail("FAT uboot.env differs from the packed file")
if len(got) != 65536:
    fail("extracted size %s" % len(got))
crc = int.from_bytes(got[:4], "little")
data = got[4:]
if (zlib.crc32(data) & 0xFFFFFFFF) != crc:
    fail("crc")
pairs = []
rest = data
while rest:
    if rest[0] == 0:
        break
    z = rest.find(b"\x00")
    if z < 0:
        fail("pair is not NUL terminated")
    item = rest[:z]
    rest = rest[z + 1 :]
    if b"=" not in item:
        fail("pair missing =")
    k, v = item.split(b"=", 1)
    pairs.append((k.decode("ascii"), v.decode("ascii")))
want_pairs = [
    ("bootcmd", "run distro_bootcmd"),
    ("bootdelay", "-2"),
    ("distro_bootcmd", "for target in ${boot_targets}; do run bootcmd_${target}; done"),
]
if pairs != want_pairs:
    fail("env pairs %s" % (pairs,))
if any(rest):
    fail("padding after pairs is not zero")
open(os.path.join(tree, "uboot.env"), "wb").write(got)
open(os.path.join(tree, "README.TXT"), "wb").write(note)
PY
set +e
report=$("$ROOT/tools/frame/measure-sd-env.sh" "$d/tree")
rc=$?
set -e
printf '%s\n' "$report"
if [ "$rc" -ne 0 ]; then
    echo "test_sd_env_fat_image: measure-sd-env.sh rc $rc" >&2
    exit 1
fi
env_path=$d/tree/uboot.env
want="RESULT sd-env-location=$env_path size=65536 crc=ok name=uboot.env"
if [ "$(printf '%s\n' "$report" | tail -n 1)" != "$want" ]; then
    echo "test_sd_env_fat_image: RESULT line" >&2
    exit 1
fi
printf '%s\n' "$report" | grep -qx 'parse ok'
printf '%s\n' "$report" | grep -qx 'file uboot.env 65536'
printf '%s\n' "$report" | grep -qx 'var bootcmd=run distro_bootcmd'
printf '%s\n' "$report" | grep -qx 'var bootdelay=-2'
echo "test_sd_env_fat_image ok"
