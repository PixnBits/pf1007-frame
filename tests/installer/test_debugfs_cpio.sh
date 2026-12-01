#!/bin/sh
# Packed cpio must contain usr/sbin/debugfs. list.txt.in and pack.sh gate it.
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

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
printf 'fake-debugfs\n' > "$work/debugfs"
chmod 755 "$work/debugfs"

rel=$work/rel
mkdir -p "$rel/usr/sbin"
cp "$work/debugfs" "$rel/usr/sbin/debugfs"
(cd "$rel" && find . -print | cpio -o -H newc --quiet > "$work/rel.cpio")
image_assert_debugfs_cpio "$work/rel.cpio" "$work/debugfs" || fail "relative cpio rejected"
image_assert_debugfs_cpio "$work/rel.cpio" || fail "membership-only rejected"

python3 - "$work/abs.cpio" "/usr/sbin/debugfs" "$work/debugfs" << 'PY'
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
open(path, "wb").write(member(name, data, 0o100755) + member("TRAILER!!!", b"", 0))
PY
image_assert_debugfs_cpio "$work/abs.cpio" "$work/debugfs" || fail "absolute cpio rejected"

mkdir -p "$work/omit/usr/bin"
printf 'other\n' > "$work/omit/usr/bin/other"
(cd "$work/omit" && find . -print | cpio -o -H newc --quiet > "$work/omit.cpio")
if image_assert_debugfs_cpio "$work/omit.cpio"; then
    fail "omitted debugfs was accepted"
fi

printf 'not-debugfs\n' > "$work/bad.bin"
python3 - "$work/bad.cpio" "/usr/sbin/debugfs" "$work/bad.bin" << 'PY'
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
open(path, "wb").write(member(name, data, 0o100755) + member("TRAILER!!!", b"", 0))
PY
if image_assert_debugfs_cpio "$work/bad.cpio" "$work/debugfs"; then
    fail "wrong debugfs bytes were accepted"
fi

grep -F -q \
    'file /usr/sbin/debugfs @IMAGE@/debugfs 755 0 0' \
    "$ROOT/image/initramfs/list.txt.in" || fail "list.txt.in does not package debugfs"
grep -F -q 'image_assert_debugfs_cpio' "$ROOT/image/initramfs/pack.sh" \
    || fail "pack.sh does not check debugfs membership"

echo "test_debugfs_cpio ok"
