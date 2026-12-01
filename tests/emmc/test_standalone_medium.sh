#!/bin/sh
# The boot-medium helper mounts p2 of mmc2 when pf_boot=mmc2, else p2 of mmc0.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
helper=$ROOT/image/initramfs/pf-boot-medium.sh
if [ ! -f "$helper" ]; then
    printf '%s\n' "test_standalone_medium: helper missing" >&2
    exit 1
fi
T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
mkdir -p "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
mkdir -p "$T/sys/block/mmcblk0" "$T/sys/block/mmcblk2"
ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 \
    "$T/sys/block/mmcblk0/device"
ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
    "$T/sys/block/mmcblk2/device"
printf 'SD\n' > "$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
printf 'MMC\n' > "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"

mount() {
    printf '%s\n' "$*" >> "$T/mount.log"
    return 0
}

# shellcheck disable=SC1090
. "$helper"
export PF_SYSFS=$T/sys
export PF_BOOT_MEDIUM_WAIT=0

run_one() {
    _label=$1
    _cmd=$2
    _want=$3
    : > "$T/mount.log"
    PF_CMDLINE=$_cmd
    export PF_CMDLINE
    _got=$(pf_select_boot_disk) || {
        printf '%s\n' "test_standalone_medium: $_label select failed" >&2
        exit 1
    }
    if [ "$_got" != "$_want" ]; then
        printf '%s\n' "test_standalone_medium: $_label disk $_got" >&2
        exit 1
    fi
    pf_mount_boot_p2 || {
        printf '%s\n' "test_standalone_medium: $_label mount failed" >&2
        exit 1
    }
    if ! grep -q "/dev/${_want}p2" "$T/mount.log"; then
        printf '%s\n' "test_standalone_medium: $_label did not mount ${_want}p2" >&2
        cat "$T/mount.log" >&2
        exit 1
    fi
    if [ "$_want" = mmcblk2 ] && grep -q '/dev/mmcblk0p2' "$T/mount.log"; then
        printf '%s\n' "test_standalone_medium: mmc2 also mounted mmc0" >&2
        exit 1
    fi
}

run_one mmc2 "pf_boot=mmc2 pf_standalone" mmcblk2
run_one mmc0 "pf_standalone" mmcblk0
run_one explicit "pf_boot=mmc0 pf_standalone" mmcblk0

echo "test_standalone_medium ok"
