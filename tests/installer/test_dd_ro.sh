#!/bin/sh
# pf_dd_ro_range rejects non-numeric skip and count.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup
trap installer_cleanup EXIT

export PF_LIB=$ROOT/image/installer/lib
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "$PF_LIB/markers.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"
# shellcheck disable=SC1091
. "$PF_LIB/extract.sh"

export PF_WORK=$T/work
mkdir -p "$PF_WORK"
rm -f "$T/screen.txt"

# awk would coerce 512abc to 512 (aligned, GNU dd would then succeed).
# The digit check must reject it before that.
set +e
( pf_dd_ro_range "$T/emmc.img" "$T/work/out.bin" "512abc" "512" )
rc=$?
set -e
if [ "$rc" -eq 0 ]; then
    echo "awk-coerced skip was accepted" >&2
    exit 1
fi
if [ ! -f "$T/screen.txt" ] || ! grep -q E-08 "$T/screen.txt"; then
    echo "non-numeric skip missing E-08" >&2
    cat "$T/screen.txt" 2>/dev/null || true
    exit 1
fi

rm -f "$T/screen.txt" "$T/work/out.bin"
set +e
( pf_dd_ro_range "$T/emmc.img" "$T/work/out.bin" "0" "512xyz" )
rc=$?
set -e
if [ "$rc" -eq 0 ]; then
    echo "awk-coerced count was accepted" >&2
    exit 1
fi
if [ ! -f "$T/screen.txt" ] || ! grep -q E-08 "$T/screen.txt"; then
    echo "non-numeric count missing E-08" >&2
    cat "$T/screen.txt" 2>/dev/null || true
    exit 1
fi

echo "test_dd_ro ok"
