#!/bin/sh
# E-01 with PF_REPORT unset must still write pf1007-report.txt on p4.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup
trap installer_cleanup EXIT

unset PF_REPORT
export PF_MMC_WAIT_S=0
rm -rf "$T/sys/block/mmcblk2"

set +e
installer_run >"$T/out" 2>"$T/err"
set -e

report=$T/p4/pf1007-report.txt
if [ ! -f "$report" ]; then
    echo "E-01 missing PFREPORT pf1007-report.txt" >&2
    cat "$T/err" >&2
    exit 1
fi
if ! grep -q 'E-01' "$report"; then
    echo "report missing E-01" >&2
    cat "$report" >&2
    exit 1
fi
if ! grep -q 'error=E-01' "$report"; then
    echo "report missing error=E-01" >&2
    cat "$report" >&2
    exit 1
fi
if grep -E '([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}|psk=' "$report"; then
    echo "report not sanitized" >&2
    exit 1
fi
installer_emmc_unchanged
installer_no_wifi_trace

# Wait/retry: mmcblk2 appears after 1s and resolve succeeds.
installer_cleanup
installer_setup
rm -rf "$T/sys/block/mmcblk2"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"
(
    sleep 1
    mkdir -p "$T/sys/block/mmcblk2"
    ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
        "$T/sys/block/mmcblk2/device"
    printf '1\n' > "$T/sys/block/mmcblk2/ro"
) &
export PF_MMC_WAIT_S=3
_got=$(pf_resolve_mmc_wait 1c11000.mmc MMC) || _got=
wait
if [ "$_got" != mmcblk2 ]; then
    echo "mmc wait did not resolve mmcblk2 (got '${_got}')" >&2
    exit 1
fi

echo "test_report_on_e01 ok"
