#!/bin/sh
# Layout constants fail closed before any partition write.
# Missing, unreadable, empty, and unset required values are E-15.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup
trap installer_cleanup EXIT

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

rm -rf "$T/inst"
cp -a "$ROOT/image/installer" "$T/inst"
export PF_INSTALLER_ROOT=$T/inst
envf=$T/inst/lib/mbr-layout.env
cp "$envf" "$T/env.good"
export PF_MKFS_LOG=$T/mkfs.log
: > "$PF_MKFS_LOG"
p3_before=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
sd_before=$(sha256sum "$T/sd.img" | awk '{ print $1 }')

restore_env() {
    if [ -e "$envf" ]; then
        chmod u+rwx "$envf" 2>/dev/null || true
        rm -rf "$envf"
    fi
    cp "$T/env.good" "$envf"
    chmod 644 "$envf"
}

expect_e15() {
    _why=$1
    restore_env
    if [ -n "${2:-}" ]; then
        # shellcheck disable=SC2086
        eval "$2"
    fi
    : > "$PF_MKFS_LOG"
    rm -f "$PF_REPORT" "$T/screen.txt" "$PF_TRACE_SPOOL" "$T/err"
    set +e
    installer_run >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        fail "$_why: installer succeeded"
    fi
    if [ ! -f "$PF_REPORT" ] || ! grep -q '^error=E-15.01$' "$PF_REPORT"; then
        echo "$_why: report" >&2
        cat "$PF_REPORT" 2>/dev/null >&2 || true
        cat "$T/err" >&2 || true
        fail "$_why: expected E-15"
    fi
    grep -q '^step=layout$' "$PF_REPORT" || fail "$_why: step"
    grep -q '^report_persist=sd-p4$' "$PF_REPORT" || fail "$_why: persist"
    if grep -q '^error=E-07' "$PF_REPORT"; then
        fail "$_why: remapped to E-07"
    fi
    if [ ! -f "$T/screen.txt" ] || ! grep -q 'E-15' "$T/screen.txt"; then
        fail "$_why: screen code"
    fi
    grep -F -q 'installer layout config error' "$T/screen.txt" || fail "$_why: screen what"
    grep -F -q "$_why" "$T/screen.txt" || fail "$_why: screen why"
    if [ ! -f "$PF_TRACE_SPOOL" ] || ! grep -F -q "layout config: $_why" "$PF_TRACE_SPOOL"; then
        echo "$_why: spool" >&2
        cat "$PF_TRACE_SPOOL" 2>/dev/null >&2 || true
        fail "$_why: log"
    fi
    if grep -F "$_why" "$PF_TRACE_SPOOL" | grep -q '/'; then
        fail "$_why: log contains a path"
    fi
    if grep -F "$envf" "$PF_REPORT" "$T/screen.txt" "$PF_TRACE_SPOOL" "$T/err" >/dev/null 2>&1; then
        fail "$_why: absolute env path leaked"
    fi
    _p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 status=none | od -An -tx1)
    [ "$_p3" = "$p3_before" ] || fail "$_why: p3 bytes changed"
    _sd=$(sha256sum "$T/sd.img" | awk '{ print $1 }')
    [ "$_sd" = "$sd_before" ] || fail "$_why: SD image changed"
    if [ -s "$PF_MKFS_LOG" ]; then
        fail "$_why: mkfs ran"
    fi
    installer_emmc_unchanged || fail "$_why: eMMC changed"
}

expect_e15 "mbr-layout.env is missing or unreadable" "rm -f \"$envf\""

expect_e15 "mbr-layout.env is missing or unreadable" "chmod 000 \"$envf\""

expect_e15 "mbr-layout.env is missing or unreadable" "rm -f \"$envf\"; mkdir \"$envf\""

expect_e15 "mbr-layout.env could not be read" "printf 'fi\n' > \"$envf\""

for _name in PF_LABEL_ID_LE PF_P1_START PF_P1_SIZE PF_P2_START PF_P2_SIZE \
    PF_P4_START PF_P4_SIZE PF_P3_START; do
    expect_e15 "$_name is empty" "sed -i 's/^${_name}=.*/${_name}=/' \"$envf\""
    expect_e15 "$_name is unset" "sed -i '/^${_name}=/d' \"$envf\""
done

expect_e15 "PF_LABEL_ID_LE is not an 8-digit hex id" \
    "sed -i 's/^PF_LABEL_ID_LE=.*/PF_LABEL_ID_LE=00:11:22:33:44:55/' \"$envf\""
if grep -F '00:11:22:33:44:55' "$PF_REPORT" "$T/screen.txt" "$PF_TRACE_SPOOL" "$T/err" \
    >/dev/null 2>&1; then
    fail "bad hex value was logged"
fi

expect_e15 "PF_P3_START is not a decimal sector count" \
    "sed -i 's/^PF_P3_START=.*/PF_P3_START=010/' \"$envf\""

expect_e15 "PF_P3_START is not a decimal sector count" \
    "sed -i 's/^PF_P3_START=.*/PF_P3_START=2147483648/' \"$envf\""

# A full inherited environment must not satisfy a missing file.
export PF_LABEL_ID_LE PF_P1_START PF_P1_SIZE PF_P2_START PF_P2_SIZE \
    PF_P4_START PF_P4_SIZE PF_P3_START
expect_e15 "mbr-layout.env is missing or unreadable" "rm -f \"$envf\""
unset PF_LABEL_ID_LE PF_P1_START PF_P1_SIZE PF_P2_START PF_P2_SIZE \
    PF_P4_START PF_P4_SIZE PF_P3_START

echo "test_layout_config ok"
