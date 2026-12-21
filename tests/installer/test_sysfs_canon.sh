#!/bin/sh
# Production sysfs: /sys/block/mmcblkN is a symlink and device's stored
# target is relative. BusyBox readlink (not readlink -f) does not contain
# the controller. Resolve must still return the SD and must not use eMMC.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
BB=/bin/busybox

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

[ -x "$BB" ] || fail "busybox is required"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
sys=$work/sys
mkdir -p "$work/bin"
ln -s "$BB" "$work/bin/readlink"

plant() {
    _soc=$sys/devices/platform/soc
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p1"
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p2"
    mkdir -p "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p4"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot0"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot1"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2p4"
    mkdir -p "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/block/mmcblk9/mmcblk9p4"
    mkdir -p "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444"
    mkdir -p "$sys/class/mmc_host" "$sys/block" "$sys/bus/platform/devices"
    ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0 \
        "$sys/block/mmcblk0"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2 \
        "$sys/block/mmcblk2"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot0 \
        "$sys/block/mmcblk2boot0"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot1 \
        "$sys/block/mmcblk2boot1"
    ln -s ../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/block/mmcblk9 \
        "$sys/block/mmcblk9"
    ln -s ../devices/platform/soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3 \
        "$sys/block/mmcblk3" 2>/dev/null || true
    mkdir -p "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3"
    ln -sfn ../devices/platform/soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3 \
        "$sys/block/mmcblk3"
    # Kernel device link: from .../block/mmcblkN/device up to the card.
    ln -s ../.. "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/device"
    ln -s ../.. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/device"
    ln -s .. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot0/device"
    ln -s .. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/mmcblk2boot1/device"
    ln -s ../.. "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/block/mmcblk9/device"
    ln -s ../.. "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/block/mmcblk3/device"
    # Partition decoy at /sys/block. Name must not win.
    ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/mmcblk0p1 \
        "$sys/block/mmcblk0p1"
    printf 'SD\n' > "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/type"
    printf 'MMC\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/type"
    printf 'SD\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:3333/type"
    printf 'SDIO\n' > "$_soc/1c10000.mmc/mmc_host/mmc3/mmc3:4444/type"
    printf '0\n' > "$_soc/1c0f000.mmc/mmc_host/mmc0/mmc0:1111/block/mmcblk0/ro"
    printf '1\n' > "$_soc/1c11000.mmc/mmc_host/mmc2/mmc2:2222/block/mmcblk2/ro"
    ln -s ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0 "$sys/class/mmc_host/mmc0"
    ln -s ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2 "$sys/class/mmc_host/mmc2"
    ln -s ../../devices/platform/soc/1c10000.mmc/mmc_host/mmc3 "$sys/class/mmc_host/mmc3"
    ln -s ../../../devices/platform/soc/1c0f000.mmc "$sys/bus/platform/devices/1c0f000.mmc"
    ln -s ../../../devices/platform/soc/1c11000.mmc "$sys/bus/platform/devices/1c11000.mmc"
    ln -s ../../../devices/platform/soc/1c10000.mmc "$sys/bus/platform/devices/1c10000.mmc"
}
plant

raw=$("$work/bin/readlink" "$sys/block/mmcblk0/device" || true)
[ "$raw" = "../.." ] || fail "fixture device link is not the kernel relative target ($raw)"
canon=$("$work/bin/readlink" -f "$sys/block/mmcblk0/device" || true)
case "$canon" in
    *1c0f000.mmc*) ;;
    *) fail "busybox readlink -f lost the SD controller" ;;
esac
case "$canon" in
    *1c11000.mmc*|*1c10000.mmc*) fail "SD canonical path includes another controller" ;;
esac

export PATH="$work/bin:/usr/bin:/bin"
export PF_SYSFS=$sys
export PF_INSTALLER_TEST=0
export PF_MMC_WAIT_S=0
# busybox ash prefers its readlink applet over PATH. That applet is the
# one the installer uses. The fixture check above already called it by path.
set +e
"$BB" ash -c '
set -eu
. "'"$ROOT"'/image/installer/lib/common.sh"
. "'"$ROOT"'/image/installer/lib/identify.sh"
raw=$(readlink "$PF_SYSFS/block/mmcblk0/device" || true)
[ "$raw" = "../.." ]
sd=$(pf_resolve_mmc 1c0f000.mmc SD) || sd=
emmc=$(pf_resolve_mmc 1c11000.mmc MMC) || emmc=
wifi=$(pf_resolve_mmc 1c10000.mmc SD) || wifi=
decoy=$(pf_resolve_mmc 1c11000.mmc SD) || decoy=
printf "%s\n" "$sd" > "'"$work"'/sd"
printf "%s\n" "$emmc" > "'"$work"'/emmc"
printf "%s\n" "$wifi" > "'"$work"'/wifi"
printf "%s\n" "$decoy" > "'"$work"'/decoy"
if ! pf_refuse_node /dev/mmcblk0; then
    echo "SD controller was refused" >&2
    exit 1
fi
if ! pf_refuse_node /dev/mmcblk2; then
    echo "eMMC controller was refused" >&2
    exit 1
fi
if ! pf_refuse_node /dev/mmcblk2boot0; then
    echo "eMMC boot node was refused" >&2
    exit 1
fi
if ! pf_refuse_node /dev/mmcblk9; then
    echo "SD-typed disk on the eMMC controller was refused" >&2
    exit 1
fi
if pf_refuse_node /dev/mmcblk3; then
    echo "wifi controller was allowed" >&2
    exit 1
fi
if pf_refuse_node /dev/mmcblk0p1; then
    echo "partition node was allowed" >&2
    exit 1
fi
if pf_refuse_node /dev/sda; then
    echo "non-mmc node was allowed" >&2
    exit 1
fi
' >"$work/ash.out" 2>"$work/ash.err"
_ash=$?
set -e
if [ "$_ash" -ne 0 ]; then
    cat "$work/ash.err" >&2
    fail "busybox ash fixture exited $_ash"
fi
[ "$(cat "$work/sd")" = mmcblk0 ] || fail "SD resolved to $(cat "$work/sd")"
[ "$(cat "$work/emmc")" = mmcblk2 ] || fail "eMMC resolved to $(cat "$work/emmc")"
[ -z "$(cat "$work/wifi")" ] || fail "wifi was selected as SD"
[ "$(cat "$work/decoy")" = mmcblk9 ] || fail "SD on the eMMC host resolved to $(cat "$work/decoy")"
[ "$(cat "$work/sd")" != "$(cat "$work/decoy")" ] || fail "SD host resolved to the eMMC decoy"

echo "test_sysfs_canon ok"
