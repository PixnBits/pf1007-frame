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

# Kernel sysfs: /sys/block/mmcblkN is a symlink into the real block
# directory. The device link stored there is relative and does not name
# the controller. Boot and partition links are ".." and have no type.
plant_kernel_sysfs() {
    _k=$T/sysk
    _soc=$_k/devices/platform/soc
    rm -rf "$_k"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot0"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot1"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2p1"
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0"
    mkdir -p "$_k/block"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2 \
        "$_k/block/mmcblk2"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot0 \
        "$_k/block/mmcblk2boot0"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot1 \
        "$_k/block/mmcblk2boot1"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2p1 \
        "$_k/block/mmcblk2p1"
    ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0 \
        "$_k/block/mmcblk0"
    ln -s ../../../mmc2:0001 \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/device"
    ln -s ../.. \
        "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0/device"
    ln -s .. \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot0/device"
    ln -s .. \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2boot1/device"
    ln -s .. \
        "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/block/mmcblk2/mmcblk2p1/device"
    printf 'MMC\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
    printf 'SD\n' > "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
}

assert_kernel_link() {
    _node=$1
    _raw_want=$2
    _ctl=$3
    _other=$4
    _raw=$(readlink "$T/sysk/block/$_node/device" || true)
    if [ "$_raw" != "$_raw_want" ]; then
        printf '%s\n' "test_standalone_medium: $_node raw $_raw" >&2
        exit 1
    fi
    case $_raw in
        *"$_ctl"*|*"$_other"*)
            printf '%s\n' "test_standalone_medium: $_node raw names a controller ($_raw)" >&2
            exit 1
            ;;
    esac
    _canon=$(readlink -f "$T/sysk/block/$_node/device" || true)
    case $_canon in
        *"$_ctl"*) ;;
        *)
            printf '%s\n' "test_standalone_medium: $_node canon lost $_ctl ($_canon)" >&2
            exit 1
            ;;
    esac
    case $_canon in
        *"$_other"*)
            printf '%s\n' "test_standalone_medium: $_node canon includes $_other" >&2
            exit 1
            ;;
    esac
}

kernel_one() {
    _label=$1
    _cmd=$2
    _want=$3
    : > "$T/mount.log"
    PF_CMDLINE=$_cmd
    export PF_CMDLINE
    _raw=$(readlink "$T/sysk/block/$_want/device" || true)
    _canon=$(readlink -f "$T/sysk/block/$_want/device" || true)
    _got=$(pf_select_boot_disk) || {
        printf '%s\n' "test_standalone_medium: $_label select failed raw=$_raw canon=$_canon" >&2
        return 1
    }
    if [ "$_got" != "$_want" ]; then
        printf '%s\n' "test_standalone_medium: $_label disk $_got raw=$_raw canon=$_canon" >&2
        return 1
    fi
    case $_got in
        *boot*|*rpmb*|*p[0-9]*)
            printf '%s\n' "test_standalone_medium: $_label selected $_got" >&2
            return 1
            ;;
    esac
    pf_mount_boot_p2 || {
        printf '%s\n' "test_standalone_medium: $_label mount failed" >&2
        return 1
    }
    if ! grep -q "/dev/${_want}p2" "$T/mount.log"; then
        printf '%s\n' "test_standalone_medium: $_label did not mount ${_want}p2" >&2
        cat "$T/mount.log" >&2
        return 1
    fi
    if grep -q '/dev/mmcblk2boot' "$T/mount.log"; then
        printf '%s\n' "test_standalone_medium: $_label mounted a boot partition" >&2
        return 1
    fi
    return 0
}

plant_kernel_sysfs
export PF_SYSFS=$T/sysk
assert_kernel_link mmcblk2 '../../../mmc2:0001' 1c11000.mmc 1c0f000.mmc
assert_kernel_link mmcblk0 '../..' 1c0f000.mmc 1c11000.mmc
_braw=$(readlink "$T/sysk/block/mmcblk2boot0/device" || true)
if [ "$_braw" != ".." ]; then
    printf '%s\n' "test_standalone_medium: boot0 raw $_braw" >&2
    exit 1
fi
if [ -e "$T/sysk/block/mmcblk2boot0/device/type" ] \
    || [ -e "$T/sysk/block/mmcblk2p1/device/type" ]; then
    printf '%s\n' "test_standalone_medium: boot or partition has a type file" >&2
    exit 1
fi
_kfail=0
kernel_one kernel-mmc2 "pf_boot=mmc2 pf_standalone" mmcblk2 || _kfail=1
kernel_one kernel-sd "pf_standalone" mmcblk0 || _kfail=1
if [ "$_kfail" -ne 0 ]; then
    exit 1
fi

echo "test_standalone_medium ok"
