#!/bin/sh
# Static plus dry-run: no insmod aic8800 or wpa_supplicant in pf_firstboot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

if grep -nE '^[^#]*insmod[[:space:]]+aic8800' "$ROOT/image/installer"/*.sh \
    "$ROOT/image/installer"/lib/*.sh "$ROOT/image/installer"/targets/*.sh \
    ${ROOT}/image/initramfs/init 2>/dev/null; then
    echo "insmod aic8800 in firstboot path" >&2
    exit 1
fi
if grep -nE '^[^#]*wpa_supplicant' "$ROOT/image/installer"/*.sh \
    "$ROOT/image/installer"/lib/*.sh "$ROOT/image/installer"/targets/*.sh; then
    echo "wpa_supplicant in installer" >&2
    exit 1
fi

installer_setup
trap installer_cleanup EXIT
installer_run >/dev/null 2>"$T/run.err" || true
if grep -E 'insmod aic8800|wpa_supplicant' "$PF_LOG" "$T/run.err" 2>/dev/null; then
    echo "wifi start in trace" >&2
    exit 1
fi
echo "test_no_wifi ok"
