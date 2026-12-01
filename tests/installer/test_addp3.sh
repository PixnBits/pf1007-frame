#!/bin/sh
# BLKPG helper: mocked ioctl, fake sysfs, regular files only. No real block devices.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

d=$(mktemp -d)
pf_tmp_register "$d"
trap 'rm -rf "$d"' EXIT

cc -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE -DPF_ADDP3_TEST \
    -o "$d/addp3" "$ROOT/tools/fw/addp3.c"
cc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -D_GNU_SOURCE -DPF_ADDP3_TEST -o "$d/addp3-asan" "$ROOT/tools/fw/addp3.c"
cc -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE \
    -o "$d/addp3-prod" "$ROOT/tools/fw/addp3.c"

envf=$ROOT/image/installer/lib/mbr-layout.env
start=$(awk -F= '/^PF_P3_START=/{ print $2 }' "$envf")
[ "$start" = 2295808 ] || fail "PF_P3_START drifted"
grep -q '2295808u' "$ROOT/tools/fw/addp3.c" || fail "helper start constant drifted"

plant() {
    _root=$1
    _base=${2:-mmcblk0}
    _link=${3:-../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001}
    _typ=${4:-SD}
    rm -rf "$_root"
    mkdir -p "$_root/sys/block/$_base" \
        "$_root/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001" \
        "$_root/proc/device-tree" \
        "$_root/dev"
    printf 'pixnbits,pf1007\0allwinner,sun8i-a33\0' > "$_root/proc/device-tree/compatible"
    printf '%s\n' "$_typ" > "$_root/sys/block/$_base/device.type"
    # device is a symlink; type is a file beside the target.
    mkdir -p "$_root/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
    printf '%s\n' "$_typ" \
        > "$_root/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
    ln -sfn "$_link" "$_root/sys/block/$_base/device"
    if [ "$_link" != ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 ]; then
        mkdir -p "$(dirname "$_root/sys/block/$_base/fake")"
    fi
}

write_p3() {
    _img=$1
    _start=${2:-2295808}
    _size=${3:-1000}
    _type=${4:-131}
    _boot=${5:-0}
    python3 - "$_img" "$_start" "$_size" "$_type" "$_boot" << 'PY'
import struct, sys
path, start, size, typ, boot = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
buf = bytearray(512)
buf[510], buf[511] = 0x55, 0xAA
off = 446 + 2 * 16
buf[off] = boot
buf[off + 4] = typ
struct.pack_into("<I", buf, off + 8, start)
struct.pack_into("<I", buf, off + 12, size)
open(path, "wb").write(buf)
PY
}

run_test() {
    _bin=$1
    _root=$2
    shift 2
    PF_SYSFS="$_root/sys" PF_PROC="$_root/proc" PF_DEV_ROOT="$_root/dev" \
        PF_ADDP3_IOCTL_LOG="$_root/ioctl.log" PF_ADDP3_ALLOW_REG=1 \
        "$_bin" "$@"
}

plant "$d/ok"
write_p3 "$d/ok/dev/mmcblk0"
: > "$d/ok/ioctl.log"
run_test "$d/addp3" "$d/ok" "$d/ok/dev/mmcblk0" || fail "good SD p3 refused"
grep -q 'op=1' "$d/ok/ioctl.log" || fail "ioctl op"
grep -q 'pno=3' "$d/ok/ioctl.log" || fail "ioctl pno"
want_start=$(awk -v s="$start" 'BEGIN { printf "%.0f\n", s * 512 }')
grep -q "start=$want_start" "$d/ok/ioctl.log" || fail "ioctl start"
if grep -q 'op=2' "$d/ok/ioctl.log"; then
    fail "DEL ioctl"
fi

ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
    PF_SYSFS="$d/ok/sys" PF_PROC="$d/ok/proc" PF_DEV_ROOT="$d/ok/dev" \
    PF_ADDP3_IOCTL_LOG="$d/ok/ioctl-asan.log" PF_ADDP3_ALLOW_REG=1 \
    "$d/addp3-asan" "$d/ok/dev/mmcblk0" || fail "asan run"

# Kernel topology: /sys/block entry is a symlink and device is ../..
# from the physical block/<disk> directory, not a controller-bearing link.
physical="$d/ok/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
mkdir -p "$physical/block"
mv "$d/ok/sys/block/mmcblk0" "$physical/block/mmcblk0"
ln -s ../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/block/mmcblk0 "$d/ok/sys/block/mmcblk0"
rm "$physical/block/mmcblk0/device"
ln -s ../.. "$physical/block/mmcblk0/device"
run_test "$d/addp3" "$d/ok" "$d/ok/dev/mmcblk0" || fail "kernel relative device link refused"

# Regular file is not a block device unless the test seam is set.
plant "$d/reg"
write_p3 "$d/reg/dev/mmcblk0"
if PF_SYSFS="$d/reg/sys" PF_PROC="$d/reg/proc" PF_DEV_ROOT="$d/reg/dev" \
    PF_ADDP3_IOCTL_LOG="$d/reg/ioctl.log" \
    "$d/addp3" "$d/reg/dev/mmcblk0"; then
    fail "regular file accepted without ALLOW_REG"
fi

# argv mismatch: eMMC path
plant "$d/emmcarg"
write_p3 "$d/emmcarg/dev/mmcblk0"
mkdir -p "$d/emmcarg/dev"
: > "$d/emmcarg/dev/mmcblk2"
if run_test "$d/addp3" "$d/emmcarg" "$d/emmcarg/dev/mmcblk2"; then
    fail "eMMC argv accepted"
fi
if [ -s "$d/emmcarg/ioctl.log" ] && grep -q 'pno=' "$d/emmcarg/ioctl.log"; then
    fail "eMMC argv reached ioctl"
fi

# no SD, only eMMC
plant "$d/onlyemmc" mmcblk2 ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 MMC
mkdir -p "$d/onlyemmc/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
printf 'MMC\n' > "$d/onlyemmc/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
    "$d/onlyemmc/sys/block/mmcblk2/device"
write_p3 "$d/onlyemmc/dev/mmcblk2"
if run_test "$d/addp3" "$d/onlyemmc" "$d/onlyemmc/dev/mmcblk2"; then
    fail "eMMC-only accepted"
fi

# type MMC on the SD controller
plant "$d/mmc" mmcblk0 ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 MMC
printf 'MMC\n' > "$d/mmc/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
write_p3 "$d/mmc/dev/mmcblk0"
if run_test "$d/addp3" "$d/mmc" "$d/mmc/dev/mmcblk0"; then
    fail "MMC type accepted"
fi

# SD type, link text names both SD and eMMC hosts.
plant "$d/both"
mkdir -p "$d/both/sys/block/mmcblk0/1c0f000.mmc/1c11000.mmc/target"
printf 'SD\n' > "$d/both/sys/block/mmcblk0/1c0f000.mmc/1c11000.mmc/target/type"
ln -sfn '1c0f000.mmc/1c11000.mmc/target' "$d/both/sys/block/mmcblk0/device"
write_p3 "$d/both/dev/mmcblk0"
if run_test "$d/addp3" "$d/both" "$d/both/dev/mmcblk0"; then
    fail "eMMC substring accepted"
fi

# Unknown controller (not 1c0f000, not the eMMC/wifi refuse list).
plant "$d/unk" mmcblk0 ../../devices/platform/soc/1c12000.mmc/host SD
mkdir -p "$d/unk/sys/devices/platform/soc/1c12000.mmc/host"
printf 'SD\n' > "$d/unk/sys/devices/platform/soc/1c12000.mmc/host/type"
ln -sfn ../../devices/platform/soc/1c12000.mmc/host "$d/unk/sys/block/mmcblk0/device"
write_p3 "$d/unk/dev/mmcblk0"
if run_test "$d/addp3" "$d/unk" "$d/unk/dev/mmcblk0"; then
    fail "unknown controller accepted"
fi

# wrong controller
plant "$d/wifi" mmcblk0 ../../devices/platform/soc/1c10000.mmc/mmc_host/mmc1/mmc1:0001 SD
mkdir -p "$d/wifi/sys/devices/platform/soc/1c10000.mmc/mmc_host/mmc1/mmc1:0001"
printf 'SD\n' > "$d/wifi/sys/devices/platform/soc/1c10000.mmc/mmc_host/mmc1/mmc1:0001/type"
write_p3 "$d/wifi/dev/mmcblk0"
if run_test "$d/addp3" "$d/wifi" "$d/wifi/dev/mmcblk0"; then
    fail "wifi controller accepted"
fi

# missing compatible
plant "$d/nodt"
printf 'allwinner,sun8i-a33\0' > "$d/nodt/proc/device-tree/compatible"
write_p3 "$d/nodt/dev/mmcblk0"
if run_test "$d/addp3" "$d/nodt" "$d/nodt/dev/mmcblk0"; then
    fail "missing compatible accepted"
fi

# partition name only
plant "$d/part" mmcblk0p3 ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 SD
mkdir -p "$d/part/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
printf 'SD\n' > "$d/part/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
write_p3 "$d/part/dev/mmcblk0p3"
if run_test "$d/addp3" "$d/part" "$d/part/dev/mmcblk0p3"; then
    fail "partition device accepted"
fi

# empty p3 slot
plant "$d/empty"
write_p3 "$d/empty/dev/mmcblk0" 0 0 0 0
if run_test "$d/addp3" "$d/empty" "$d/empty/dev/mmcblk0"; then
    fail "empty p3 accepted"
fi

# FAT type with the release start still refused
plant "$d/fat"
write_p3 "$d/fat/dev/mmcblk0" 2295808 1000 12 0
if run_test "$d/addp3" "$d/fat" "$d/fat/dev/mmcblk0"; then
    fail "non-Linux p3 type accepted"
fi

# wrong start
plant "$d/start"
write_p3 "$d/start/dev/mmcblk0" 2048 1000 131 0
if run_test "$d/addp3" "$d/start" "$d/start/dev/mmcblk0"; then
    fail "wrong p3 start accepted"
fi

# extra args
plant "$d/ok2"
write_p3 "$d/ok2/dev/mmcblk0"
if run_test "$d/addp3" "$d/ok2" "$d/ok2/dev/mmcblk0" extra; then
    fail "extra args accepted"
fi

# Two SD whole disks: refuse rather than pick one.
plant "$d/two"
mkdir -p "$d/two/sys/block/mmcblk1" \
    "$d/two/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0002"
printf 'SD\n' > "$d/two/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0002/type"
ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0002 \
    "$d/two/sys/block/mmcblk1/device"
write_p3 "$d/two/dev/mmcblk0"
write_p3 "$d/two/dev/mmcblk1"
# No argv: production refuses two SDs. A unique-disk mutation would pick one.
if run_test "$d/addp3" "$d/two"; then
    fail "two SD disks accepted"
fi

# ioctl failure
plant "$d/iofail"
write_p3 "$d/iofail/dev/mmcblk0"
if PF_ADDP3_IOCTL_FAIL=1 run_test "$d/addp3" "$d/iofail" "$d/iofail/dev/mmcblk0"; then
    fail "ioctl failure succeeded"
fi

# Production binary: refuse on this host. Never pass a block device.
set +e
"$d/addp3-prod" >"$d/prod.out" 2>"$d/prod.err"
prc=$?
set -e
[ "$prc" -ne 0 ] || fail "production helper succeeded on host"
if grep -qi 'ioctl' "$d/prod.err"; then
    fail "production helper reached ioctl on host"
fi
set +e
"$d/addp3-prod" /dev/null >"$d/prod2.out" 2>"$d/prod2.err"
prc=$?
set -e
[ "$prc" -ne 0 ] || fail "production helper accepted /dev/null"

echo "test_addp3 ok"
