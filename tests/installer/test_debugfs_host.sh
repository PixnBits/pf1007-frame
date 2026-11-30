#!/bin/sh
# Host-native debugfs from the pinned e2fsprogs tarball against a synthetic
# ext4 shaped like the stock system volume. No vendor firmware bytes.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

_sum=$(awk '$1 == "e2fsprogs" { print $3; exit }' "$ROOT/image/sources.lock")
[ -n "$_sum" ] || fail "sources.lock has no e2fsprogs entry"
_url=$(awk '$1 == "e2fsprogs" { print $2; exit }' "$ROOT/image/sources.lock")
case "$_url" in
    https://mirrors.edge.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.0/*) ;;
    *) fail "e2fsprogs URL is not the 1.47.0 kernel.org pin" ;;
esac

_tarball=
if [ -n "${PF_SRC_CACHE:-}" ] && [ -f "$PF_SRC_CACHE/e2fsprogs" ]; then
    _tarball=$PF_SRC_CACHE/e2fsprogs
elif [ -f "$ROOT/out/src-cache/e2fsprogs" ]; then
    _tarball=$ROOT/out/src-cache/e2fsprogs
else
    fail "pinned e2fsprogs tarball is missing"
fi
_got=$(sha256sum "$_tarball" | awk '{ print $1 }')
[ "$_got" = "$_sum" ] || fail "e2fsprogs tarball hash mismatch"

mkdir -p "$ROOT/out/host"
_dbg=$ROOT/out/host/debugfs
_stamp=$ROOT/out/host/debugfs.stamp
if [ ! -x "$_dbg" ] || [ ! -f "$_stamp" ] || [ "$(cat "$_stamp")" != "$_sum" ]; then
    _tmp=$(mktemp -d "${TMPDIR:-/tmp}/e2fsprogs-host.XXXXXX")
    pf_tmp_register "$_tmp"
    _src=$_tmp/src
    _obj=$_tmp/obj
    mkdir -p "$_src" "$_obj"
    tar -xJf "$_tarball" -C "$_src" --strip-components=1
    (
        cd "$_obj"
        "$_src/configure" \
            --enable-libuuid --enable-libblkid \
            --disable-nls --disable-tls --disable-uuidd --disable-tdb \
            --disable-imager --disable-resizer --disable-defrag --disable-fuse2fs \
            --disable-fsck --disable-elf-shlibs --disable-backtrace \
            --disable-e2initrd-helper \
            CFLAGS="-Os" LDFLAGS="-static" >"$_tmp/configure.log" 2>&1 \
            || { cat "$_tmp/configure.log" >&2; fail "e2fsprogs configure failed"; }
        make -j"$(nproc)" libs >"$_tmp/libs.log" 2>&1 \
            || { cat "$_tmp/libs.log" >&2; fail "e2fsprogs libs failed"; }
        make -C debugfs debugfs.static >"$_tmp/debugfs.log" 2>&1 \
            || { cat "$_tmp/debugfs.log" >&2; fail "debugfs.static failed"; }
    )
    strip -o "$_dbg" "$_obj/debugfs/debugfs.static"
    chmod 755 "$_dbg"
    printf '%s\n' "$_sum" > "$_stamp"
    rm -rf "$_tmp"
fi

"$_dbg" -V 2>&1 | grep -q '1.47.0' || fail "host debugfs is not 1.47.0"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/extract.sh"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
tree=$work/tree
mkdir -p "$tree/vendor/modules"
printf 'gsl-dummy\n' > "$tree/vendor/modules/gslX680new.ko"
pf_wifi_names | while IFS= read -r _name; do
    [ -n "$_name" ] || continue
    printf 'wifi-%s\n' "$_name" > "$tree/vendor/modules/$_name"
done
mke2fs -q -F -t ext4 -O ^has_journal -L system -d "$tree" "$work/sys.ext4" 1M \
    >/dev/null

dump=$work/gsl.out
rm -f "$dump"
_q=$(pf_debugfs_quote "$dump")
export PF_DEBUGFS=$_dbg
if ! pf_debugfs -c -R "dump /vendor/modules/gslX680new.ko $_q" "$work/sys.ext4" \
    >/dev/null 2>"$work/debugfs.err"; then
    cat "$work/debugfs.err" >&2
    fail "pinned debugfs dump failed"
fi
cmp -s "$dump" "$tree/vendor/modules/gslX680new.ko" || fail "dumped bytes differ"

grep -F -q 'pf_debugfs()' "$ROOT/image/installer/lib/extract.sh" \
    || fail "extract.sh does not use pf_debugfs"
grep -F -q '${PF_DEBUGFS:-/usr/sbin/debugfs}' "$ROOT/image/installer/lib/extract.sh" \
    || fail "extract.sh default is not the bundled path"

echo "test_debugfs_host ok"
