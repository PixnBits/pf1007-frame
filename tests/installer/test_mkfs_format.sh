#!/bin/sh
# Test mode formats PF_P3_IMG with the shared argv. A BusyBox-shaped stub
# rejects -t and any flag outside the initrd usage. Format failure is E-18.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    cat "$T/err" 2>/dev/null >&2 || true
    cat "$T/out" 2>/dev/null >&2 || true
    cat "$PF_REPORT" 2>/dev/null >&2 || true
    cat "$PF_LOG" 2>/dev/null >&2 || true
    exit 1
}

if grep -n 'mke2fs' "$ROOT/image/installer/lib/layout.sh" | grep -q '|| true'; then
    fail "mke2fs status is swallowed"
fi

export PF_LIB=$ROOT/image/installer/lib
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "$PF_LIB/markers.sh"
# shellcheck disable=SC1091
. "$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"

ORIG_PATH=$PATH

setup_case() {
    installer_cleanup 2>/dev/null || true
    installer_setup
    export PF_WORK=$T/work
    export PF_INSTALLER_TEST=1
    mkdir -p "$T/bin"
    installer_busybox_mke2fs_stub "$T/bin/mke2fs"
    export PATH="$T/bin:$ORIG_PATH"
    export PF_MKE2FS_STUB_LOG=$T/mke2fs.args
    export PF_MKE2FS_STUB_MODE=${1:-ok}
    unset PF_MKE2FS_STUB_RC || true
    export PF_P3_IMG=$T/p3img
    : > "$T/mke2fs.args"
    : > "$PF_LOG"
    rm -f "$PF_REPORT"
}

label_hex() {
    dd if="$1" bs=1 skip=1144 count=16 2>/dev/null \
        | od -An -tx1 | tr -d ' \n\t' | tr 'A-F' 'a-f'
}

magic_hex() {
    dd if="$1" bs=1 skip=1080 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n'
}

run_mkfs() {
    set +e
    ( pf_mkfs_p3 ) >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
}

expect_e18() {
    if [ "$_rc" -eq 0 ]; then
        fail "$1 returned 0"
    fi
    grep -q '^error=E-18.01$' "$PF_REPORT" || fail "$1 is not E-18.01"
    if grep -q '^error=E-07' "$PF_REPORT"; then
        fail "$1 mapped to E-07"
    fi
    installer_emmc_unchanged || fail "$1 changed eMMC"
}

echo 'mkfs-format-ok' >&2
setup_case ok
run_mkfs
if [ "$_rc" -ne 0 ]; then
    fail "format did not finish ($_rc)"
fi
if [ -f "$PF_REPORT" ] && grep -q '^error=' "$PF_REPORT"; then
    fail "format wrote an error"
fi
_mg=$(magic_hex "$PF_P3_IMG")
case "$_mg" in
    53ef|53EF) ;;
    *) fail "magic $_mg" ;;
esac
[ "$(label_hex "$PF_P3_IMG")" = 50464241434b55500000000000000000 ] || fail "label"
grep -F -q 'mkfs rc=0' "$PF_LOG" || fail "breadcrumb"
_joined=$(tr '\n' ' ' < "$PF_WORK/mke2fs.argv" | sed 's/ *$//')
_got=$(cat "$T/mke2fs.args")
[ "$_got" = "$_joined $PF_P3_IMG" ] || fail "argv drifted: $_got"
case " $_got " in
    *" -t "*) fail "argv passed -t" ;;
esac
case "$_got" in
    *"-i 8388608"*) ;;
    *) fail "argv missing -i 8388608: $_got" ;;
esac
installer_emmc_unchanged || fail "format changed eMMC"

echo 'mkfs-stub-usage' >&2
_probe=$T/probe.img
dd if=/dev/zero of="$_probe" bs=1024 count=64 status=none
for _bad in \
    "-t ext4 -F -b 4096 -L PFBACKUP" \
    "-q -F -L PFBACKUP" \
    "-O sparse_super -F -L PFBACKUP" \
    "--help" \
    "-S -F -L PFBACKUP" \
    "-b4096 -F -L PFBACKUP"
do
    # shellcheck disable=SC2086
    set +e
    # shellcheck disable=SC2086
    "$T/bin/mke2fs" $_bad "$_probe" >"$T/probe.out" 2>"$T/probe.err"
    _prc=$?
    set -e
    if [ "$_prc" -eq 0 ]; then
        fail "stub accepted $_bad"
    fi
done
"$T/bin/mke2fs" -Fn -b 1024 -i 4096 -I 256 -m 5 -L PFBACKUP "$_probe" 1024 \
    >"$T/probe.out" 2>"$T/probe.err"
_mg=$(magic_hex "$_probe")
case "$_mg" in
    53ef|53EF) ;;
    *) fail "usage magic $_mg" ;;
esac
[ "$(label_hex "$_probe")" = 50464241434b55500000000000000000 ] || fail "usage label"

echo 'mkfs-format-rc' >&2
setup_case rc
export PF_MKE2FS_STUB_RC=4
run_mkfs
expect_e18 "mke2fs rc"
grep -F -q 'mkfs rc=4' "$PF_LOG" || fail "rc breadcrumb"

echo 'mkfs-format-magic' >&2
setup_case magic
run_mkfs
expect_e18 "bad magic"
grep -F -q 'mkfs rc=0' "$PF_LOG" || fail "magic breadcrumb"
grep -F -q 'mkfs verify fail' "$PF_LOG" || fail "magic verify"

echo 'mkfs-format-label' >&2
setup_case label
run_mkfs
expect_e18 "bad label"
grep -F -q 'mkfs verify fail' "$PF_LOG" || fail "label verify"

echo 'mkfs-format-fault' >&2
setup_case ok
export PF_FAULT=mkfs:fail
run_mkfs
expect_e18 "fault"
grep -F -q 'mkfs rc=1' "$PF_LOG" || fail "fault breadcrumb"

# Host mke2fs on sparse files. BusyBox 1.37 ignores -N; -i 8388608 is the
# flag the frame uses. Inode counts: 4 GiB = 512, 28 GiB = 3584, 64 GiB = 8192.
echo 'mkfs-inodes-sparse' >&2
PATH=$ORIG_PATH
export PATH
_mkfs=
if command -v busybox >/dev/null 2>&1 && busybox --list 2>/dev/null | grep -qx mke2fs; then
    _mkfs='busybox mke2fs'
elif command -v mke2fs >/dev/null 2>&1; then
    _mkfs='mke2fs'
fi
if [ -z "$_mkfs" ] || ! command -v dumpe2fs >/dev/null 2>&1; then
    echo "host mke2fs or dumpe2fs missing; argv check only" >&2
else
    _inode_case() {
        _label=$1
        _bytes=$2
        _want=$3
        _img=$T/sparse-$_label.img
        rm -f "$_img"
        truncate -s "$_bytes" "$_img"
        set --
        while IFS= read -r _arg; do
            [ -n "$_arg" ] || continue
            set -- "$@" "$_arg"
        done << EOF
$(pf_mke2fs_backup_argv)
EOF
        set +e
        # shellcheck disable=SC2086
        $_mkfs "$@" "$_img" >"$T/sparse.out" 2>"$T/sparse.err"
        _mrc=$?
        set -e
        if [ "$_mrc" -ne 0 ]; then
            cat "$T/sparse.err" >&2 || true
            fail "$_label mke2fs rc $_mrc"
        fi
        _mg=$(magic_hex "$_img")
        case "$_mg" in
            53ef|53EF) ;;
            *) fail "$_label magic $_mg" ;;
        esac
        [ "$(label_hex "$_img")" = 50464241434b55500000000000000000 ] \
            || fail "$_label label"
        _inodes=$(dumpe2fs -h "$_img" 2>/dev/null | awk -F: '
            $1 ~ /^Inode count/ { gsub(/ /, "", $2); print $2; exit }')
        [ -n "$_inodes" ] || fail "$_label inode count missing"
        if [ "$_inodes" -ge 20000 ]; then
            fail "$_label inode count $_inodes is the default table"
        fi
        [ "$_inodes" = "$_want" ] || fail "$_label inodes $_inodes want $_want"
        rm -f "$_img"
    }
    _inode_case 4g 4294967296 512
    _inode_case 28g 30064771072 3584
    _inode_case 64g 68719476736 8192
fi

echo "test_mkfs_format ok"
installer_cleanup
