#!/bin/sh
# Production p3 size is PF_SD_BYTES/512. PF_SD_SECTORS must not mask that path.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

fail() {
    printf '%s\n' "$1" >&2
    if [ -n "${T:-}" ]; then
        cat "$T/err" 2>/dev/null >&2 || true
        cat "$PF_REPORT" 2>/dev/null >&2 || true
        cat "$PF_TRACE_SPOOL" 2>/dev/null >&2 || true
    fi
    exit 1
}

if grep -E 'PF_SD_SECTORS[:?]' "$ROOT/image/installer/lib/layout.sh"; then
    fail "layout.sh still reads PF_SD_SECTORS"
fi

p3_size() {
    dd if="$T/sd.img" bs=1 skip=490 count=4 2>/dev/null | od -An -tu4 | awk '{ print $1 }'
}

want_secs() {
    wc -c < "$T/sd.img" | awk '{ print int($1/512) }'
}

echo 'sd-sectors-unset' >&2
installer_setup
trap installer_cleanup EXIT
unset PF_SD_SECTORS
set +e
installer_run >"$T/out" 2>"$T/err"
set -e
p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 2>/dev/null | od -An -tx1 | tr -d ' \n')
case "$p3" in
    *00000000000000000000000000000000*|'' )
        fail "unset PF_SD_SECTORS did not write p3"
        ;;
esac
_got=$(p3_size)
_want=$(($(want_secs) - PF_P3_START))
[ "$_got" = "$_want" ] || fail "unset: p3 size $_got want $_want"
if grep -q '^error=E-07' "$PF_REPORT" 2>/dev/null; then
    fail "unset remapped to E-07"
fi
grep -F -q 'mbr-guard start' "$PF_TRACE_SPOOL" || fail "mbr-guard start"
grep -F -q 'mbr-guard ok' "$PF_TRACE_SPOOL" || fail "mbr-guard ok"
grep -F -q 'write_p3 start' "$PF_TRACE_SPOOL" || fail "write_p3 start"
grep -F -q 'write_p3 ok' "$PF_TRACE_SPOOL" || fail "write_p3 ok"
grep -F -q 'mkfs start' "$PF_TRACE_SPOOL" || fail "mkfs start"
installer_emmc_unchanged || fail "unset changed eMMC"

echo 'sd-sectors-wrong' >&2
installer_cleanup
installer_setup
export PF_SD_SECTORS=1
set +e
installer_run >"$T/out" 2>"$T/err"
set -e
p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 2>/dev/null | od -An -tx1 | tr -d ' \n')
case "$p3" in
    *00000000000000000000000000000000*|'' )
        fail "wrong PF_SD_SECTORS prevented p3 write"
        ;;
esac
_got=$(p3_size)
_want=$(($(want_secs) - PF_P3_START))
[ "$_got" = "$_want" ] || fail "wrong: p3 size $_got want $_want (env was trusted)"
if grep -q 'E-03' "$T/screen.txt" 2>/dev/null; then
    fail "wrong PF_SD_SECTORS became E-03"
fi
installer_emmc_unchanged || fail "wrong changed eMMC"

echo 'sd-sectors-e16' >&2
installer_cleanup
installer_setup
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
p3_before=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
cat > "$T/run_layout.sh" << EOF
#!/bin/sh
set -eu
unset PF_SD_BYTES PF_SD_SECTORS
export PF_LIB="$ROOT/image/installer/lib"
export PF_SD_DEV="$T/sd.img"
export PF_WORK="$T/work"
export PF_SD_NAME=mmcblk0
export PF_INSTALLER_TEST=1
export PF_SYSFS="$T/sys"
export PF_PROC="$T/proc"
export PF_P1="$T/p1"
export PF_P3="$T/p3"
export PF_P4="$T/p4"
export PF_REPORT="$PF_REPORT"
export PF_LOG="$PF_LOG"
export PF_SCREEN="$T/screen.txt"
export PF_UI="$PF_UI"
export PF_TRACE_SPOOL="$PF_TRACE_SPOOL"
export PF_MKFS_LOG="$PF_MKFS_LOG"
# shellcheck disable=SC1091
. "\$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/trace.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/layout.sh"
pf_layout
EOF
set +e
sh "$T/run_layout.sh" >"$T/out" 2>"$T/err"
_rc=$?
set -e
[ "$_rc" -ne 0 ] || fail "missing bytes succeeded"
grep -q '^error=E-16.01$' "$PF_REPORT" || fail "expected E-16.01"
if grep -q '^error=E-07' "$PF_REPORT"; then
    fail "missing bytes remapped to E-07"
fi
_p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
[ "$_p3" = "$p3_before" ] || fail "E-16 wrote p3"
if [ -s "$PF_MKFS_LOG" ]; then
    fail "E-16 ran mkfs"
fi
installer_emmc_unchanged || fail "E-16 changed eMMC"

echo 'sd-sectors-inconsistent' >&2
installer_cleanup
installer_setup
printf '999\n' > "$T/sys/block/mmcblk0/size"
p3_before=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
cat > "$T/run_secs.sh" << EOF
#!/bin/sh
set -eu
export PF_SD_BYTES=1024
export PF_SD_NAME=mmcblk0
export PF_LIB="$ROOT/image/installer/lib"
export PF_INSTALLER_TEST=1
export PF_SYSFS="$T/sys"
export PF_PROC="$T/proc"
export PF_LOG="$PF_LOG"
export PF_REPORT="$PF_REPORT"
export PF_SCREEN="$T/screen.txt"
export PF_UI="$PF_UI"
export PF_TRACE_SPOOL="$PF_TRACE_SPOOL"
# shellcheck disable=SC1091
. "\$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/trace.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "\$PF_LIB/layout.sh"
pf_sd_sectors
EOF
set +e
sh "$T/run_secs.sh" >"$T/secs.out" 2>"$T/err"
_rc=$?
set -e
[ "$_rc" -ne 0 ] || fail "inconsistent sectors succeeded"
grep -F -q 'size: sd sectors inconsistent' "$PF_TRACE_SPOOL" "$PF_LOG" "$T/err" \
    || fail "inconsistent log"
_p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
[ "$_p3" = "$p3_before" ] || fail "inconsistent wrote p3"

echo "test_sd_sectors ok"
installer_cleanup
