#!/bin/sh
# The packed cpio payload, not the manifest, must contain mbr-layout.env.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/gates.sh"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

good=$ROOT/image/installer/lib/mbr-layout.env
[ -f "$good" ] || fail "tracked layout env missing"
work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT

# Relative newc archive, the shape gen_init_cpio's directory members use
# after a leading ./ is normalized.
rel=$work/rel
mkdir -p "$rel/usr/lib/pf1007/installer/lib"
cp "$good" "$rel/usr/lib/pf1007/installer/lib/mbr-layout.env"
(cd "$rel" && find . -print | cpio -o -H newc --quiet > "$work/rel.cpio")
image_assert_layout_env_cpio "$work/rel.cpio" "$good" || fail "relative cpio rejected"

# Absolute member name. The fixture is built here; the check uses cpio.
python3 - "$work/abs.cpio" "/usr/lib/pf1007/installer/lib/mbr-layout.env" "$good" << 'PY'
import sys
def field(n):
    return f"{n:08X}".encode()
def member(name, data, mode):
    name_b = name.encode() + b"\0"
    def pad(n):
        return (4 - (n % 4)) % 4
    name_pad = pad(110 + len(name_b))
    data_pad = pad(len(data))
    return b"".join([
        b"070701",
        field(1), field(mode), field(0), field(0), field(1), field(0),
        field(len(data)), field(0), field(0), field(0), field(0),
        field(len(name_b)), field(0),
        name_b, b"\0" * name_pad,
        data, b"\0" * data_pad,
    ])
path, name, src = sys.argv[1:]
data = open(src, "rb").read()
blob = member(name, data, 0o100644) + member("TRAILER!!!", b"", 0)
open(path, "wb").write(blob)
PY
image_assert_layout_env_cpio "$work/abs.cpio" "$good" || fail "absolute cpio rejected"

mkdir -p "$work/omit/usr/lib/pf1007/installer/lib"
printf 'other\n' > "$work/omit/usr/lib/pf1007/installer/lib/other"
(cd "$work/omit" && find . -print | cpio -o -H newc --quiet > "$work/omit.cpio")
if image_assert_layout_env_cpio "$work/omit.cpio" "$good"; then
    fail "omitted layout env was accepted"
fi

printf 'not-the-layout\n' > "$work/bad.env"
python3 - "$work/bad.cpio" "/usr/lib/pf1007/installer/lib/mbr-layout.env" "$work/bad.env" << 'PY'
import sys
def field(n):
    return f"{n:08X}".encode()
def member(name, data, mode):
    name_b = name.encode() + b"\0"
    def pad(n):
        return (4 - (n % 4)) % 4
    name_pad = pad(110 + len(name_b))
    data_pad = pad(len(data))
    return b"".join([
        b"070701",
        field(1), field(mode), field(0), field(0), field(1), field(0),
        field(len(data)), field(0), field(0), field(0), field(0),
        field(len(name_b)), field(0),
        name_b, b"\0" * name_pad,
        data, b"\0" * data_pad,
    ])
path, name, src = sys.argv[1:]
data = open(src, "rb").read()
open(path, "wb").write(member(name, data, 0o100644) + member("TRAILER!!!", b"", 0))
PY
if image_assert_layout_env_cpio "$work/bad.cpio" "$good"; then
    fail "wrong layout bytes were accepted"
fi

grep -F -q \
    'file /usr/lib/pf1007/installer/lib/mbr-layout.env image/installer/lib/mbr-layout.env 644 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package the env"
grep -F -q 'image_assert_layout_env_cpio' "$ROOT/image/initramfs/pack.sh" \
    || fail "pack.sh does not check the cpio payload"
grep -F -q \
    'file /usr/sbin/pf1007-apply @FRAME@/pf1007-apply 700 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package pf1007-apply"
grep -F -q \
    'file /usr/sbin/fw_setenv @IMAGE@/fw_printenv 755 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not copy fw_setenv"
grep -F -q \
    'file /etc/fw_env.config image/update/fw_env.config 644 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package fw_env.config"
grep -F -q \
    'file /usr/share/pf1007/update-pub.pem image/update/update-pub.pem 644 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package the update key"
grep -F -q \
    'file /usr/share/pfboot/boot-emmc.cmd image/boot/boot-emmc.cmd 644 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package boot-emmc.cmd"
grep -F -q \
    'file /usr/lib/pf1007/pf-update-commit.sh tools/frame/pf-update-commit.sh 755 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package the commit script"

echo "test_layout_env_cpio ok"
