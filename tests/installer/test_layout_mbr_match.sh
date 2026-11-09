#!/bin/sh
# Shared sfdisk MBR matches PF_LABEL_ID_LE; pf_layout_ok_release accepts it.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup
trap installer_cleanup EXIT

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"

tiny=$T/mbr-only.img
truncate -s $((1121 * 1048576)) "$tiny"
pf_sfdisk_script | sfdisk -q "$tiny"
got=$(pf_mbr_id "$tiny")
if [ "$got" != "$PF_LABEL_ID_LE" ]; then
    echo "PF_LABEL_ID_LE=$PF_LABEL_ID_LE but sfdisk MBR id=$got" >&2
    exit 1
fi
if [ "$got" != 7100f150 ]; then
    echo "expected LE encoding 7100f150, got $got" >&2
    exit 1
fi

setup_got=$(pf_mbr_id "$T/sd.img")
if [ "$setup_got" != "$PF_LABEL_ID_LE" ]; then
    echo "installer_setup MBR id=$setup_got want $PF_LABEL_ID_LE" >&2
    exit 1
fi

PF_SD_DEV=$tiny
export PF_SD_DEV
if ! pf_layout_ok_release; then
    echo "pf_layout_ok_release failed on shared sfdisk MBR" >&2
    exit 1
fi

echo "test_layout_mbr_match ok"
