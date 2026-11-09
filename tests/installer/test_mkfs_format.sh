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
    grep -q '^error=E-18$' "$PF_REPORT" || fail "$1 is not E-18"
    if grep -q '^error=E-07$' "$PF_REPORT"; then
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
case "$_got" in
    *"-t"*) fail "argv passed -t" ;;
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

echo "test_mkfs_format ok"
installer_cleanup
