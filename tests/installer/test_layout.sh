#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup
trap installer_cleanup EXIT

# Pristine: p3 is added.
installer_run >/dev/null 2>"$T/run.err" || true
p3=$(dd if="$T/sd.img" bs=1 skip=478 count=16 2>/dev/null | od -An -tx1 | tr -d ' \n')
case "$p3" in
    *00000000000000000000000000000000*|'' )
        echo "p3 was not written" >&2
        exit 1
        ;;
esac

# Wrong label-id
installer_cleanup
installer_setup
printf '\x00\x00\x00\x00' | dd of="$T/sd.img" bs=1 seek=440 conv=notrunc status=none
set +e
installer_run >/dev/null 2>"$T/run.err"
set -e
grep -q 'E-04' "$T/screen.txt"
installer_emmc_unchanged

# Extra partition in slot 2
installer_cleanup
installer_setup
installer_write_part "$T/sd.img" 2 100 100 131 0
set +e
installer_run >/dev/null 2>"$T/run.err"
set -e
grep -q 'E-04' "$T/screen.txt"

# Missing firstboot dir
installer_cleanup
installer_setup
rm -rf "$T/p1/firstboot"
set +e
installer_run >/dev/null 2>"$T/run.err"
set -e
grep -q 'E-04' "$T/screen.txt"

# /dev paths are refused in test mode.
installer_cleanup
installer_setup
export PF_SD_NODE=/dev/null
set +e
installer_run >/dev/null 2>"$T/run.err"
set -e
if ! grep -q 'refuse device path' "$T/run.err" "$PF_LOG" 2>/dev/null; then
    echo "test mode accepted a /dev path" >&2
    cat "$T/run.err" >&2
    exit 1
fi

echo "test_layout ok"
