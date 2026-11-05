#!/bin/sh
# Unknown firmware hash in the installer path warns and continues.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
if ! cmp "$ROOT/tools/fw/check-firmware.sh" \
    "$ROOT/image/installer/check-firmware.sh"; then
    echo "check-firmware.sh copies differ" >&2
    exit 1
fi
installer_setup
trap installer_cleanup EXIT
installer_run >"$T/out" 2>"$T/err" || true
if [ ! -f "$T/p1/firstboot/firmware.done" ]; then
    echo "firmware.done missing" >&2
    cat "$T/err" >&2
    exit 1
fi
if ! grep -q 'unknown firmware hash' "$T/err" "$PF_LOG" "$PF_REPORT" 2>/dev/null; then
    echo "missing unknown-hash warning" >&2
    cat "$T/err" >&2
    cat "$PF_LOG" >&2
    exit 1
fi
if ! grep -q 'warnings (unknown versions, continuing)' "$T/screen.txt" "$PF_REPORT" "$PF_LOG" 2>/dev/null; then
    echo "missing continuing status" >&2
    cat "$T/screen.txt" >&2
    exit 1
fi
if [ ! -f "$T/work/fw-check.out" ]; then
    echo "fw-check.out missing" >&2
    exit 1
fi
n=$(grep -c 'unknown firmware hash' "$T/work/fw-check.out" || true)
if [ "$n" -lt 1 ]; then
    echo "fw-check.out has no unknown-hash lines" >&2
    cat "$T/work/fw-check.out" >&2
    exit 1
fi
if ! grep -q "$n warnings (unknown versions, continuing)" "$PF_LOG" "$PF_REPORT" 2>/dev/null; then
    echo "PF_FW_WARN does not match the single-file count ($n)" >&2
    cat "$PF_LOG" >&2
    cat "$PF_REPORT" >&2
    exit 1
fi
triple=$((n * 3))
if grep -q "$triple warnings (unknown versions, continuing)" "$PF_LOG" "$PF_REPORT" 2>/dev/null; then
    echo "warning count looks tripled ($triple)" >&2
    exit 1
fi
installer_emmc_unchanged
installer_no_wifi_trace
echo "test_unknown_hash ok"
