#!/bin/sh
# Block-device branch of pf_readable_backup_src and pf_refuse_node.
# Sysfs stands in for mmcblk2, mmcblk2boot0, and mmcblk2boot1 with ro=1.
# Paths are names only. Nothing under /dev is opened.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
T=$(mktemp -d)
pf_tmp_register "$T"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

sys=$T/sys
mkdir -p "$sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
mkdir -p "$sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
mkdir -p "$sys/block/mmcblk0" "$sys/block/mmcblk2" \
    "$sys/block/mmcblk2boot0" "$sys/block/mmcblk2boot1"
ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 \
    "$sys/block/mmcblk0/device"
ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
    "$sys/block/mmcblk2/device"
ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
    "$sys/block/mmcblk2boot0/device"
ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
    "$sys/block/mmcblk2boot1/device"
printf 'SD\n' > "$sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
printf 'MMC\n' > "$sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
printf '0\n' > "$sys/block/mmcblk0/ro"
printf '1\n' > "$sys/block/mmcblk2/ro"
printf '1\n' > "$sys/block/mmcblk2boot0/ro"
printf '1\n' > "$sys/block/mmcblk2boot1/ro"

for _n in mmcblk2 mmcblk2boot0 mmcblk2boot1; do
    [ "$(cat "$sys/block/$_n/ro")" = 1 ] || fail "$_n ro is not 1"
done

export PF_INSTALLER_TEST=1
export PF_SYSFS=$sys
export PF_LOG=$T/log
export PF_EMMC_NAME=mmcblk2
PF_TEST_BLOCK_NODES='/dev/mmcblk2
/dev/mmcblk2boot0
/dev/mmcblk2boot1
/dev/mmcblk0
/dev/mmcblk1
/dev/mmcblk9
/dev/mmcblk2p1
/dev/sda
/dev/mmcblk3'
export PF_TEST_BLOCK_NODES

mkdir -p "$T/bin"
cat > "$T/bin/dd" << EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$T/dd.log"
echo "dd was called" >&2
exit 1
EOF
chmod 755 "$T/bin/dd"
: > "$T/dd.log"
export PATH="$T/bin:$PATH"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/backup.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"

for _n in /dev/mmcblk2 /dev/mmcblk2boot0 /dev/mmcblk2boot1 /dev/mmcblk0; do
    if ! pf_refuse_node "$_n"; then
        fail "whitelist refused $_n"
    fi
    if ! pf_readable_backup_src "$_n"; then
        fail "backup source refused $_n"
    fi
done

for _n in /dev/mmcblk1 /dev/mmcblk9 /dev/mmcblk2p1 /dev/sda /dev/mmcblk3; do
    if pf_refuse_node "$_n"; then
        fail "whitelist allowed $_n"
    fi
    if pf_readable_backup_src "$_n"; then
        fail "backup source allowed $_n"
    fi
done

if ! pf_gate_ro; then
    fail "ro=1 gate did not pass"
fi
grep -F -q 'eMMC ro=1' "$PF_LOG" || fail "ro gate was not logged"

if [ -s "$T/dd.log" ]; then
    cat "$T/dd.log" >&2
    fail "block whitelist read a device"
fi

echo "test_block_whitelist ok"
