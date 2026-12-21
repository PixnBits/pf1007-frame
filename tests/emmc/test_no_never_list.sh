#!/bin/sh
# Linux must not write boot0, boot1, RPMB, force_ro, EXT_CSD, or eFuses.
# The U-Boot one-shot in image/boot/boot.cmd is the only boot0 write.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
fail() {
    printf '%s\n' "test_no_never_list: $*" >&2
    exit 1
}

# Write destinations. Reads of boot1, force_ro, and rpmb size stay allowed.
# Option A may write a regular SD FAT env file. It must not name a hardware
# boot partition, RPMB, force_ro, or EXT_CSD as a destination.
pat='of=.*boot0|of=.*PF_BOOT0|>>.*boot0|of=.*boot1|of=.*PF_BOOT1|>>.*boot1|of=.*rpmb|>>.*rpmb|>.*/force_ro|mmc extcsd|sunxi_sid|/dev/sid|[^A-Za-z]efuse|of=/dev/mmcblk|of=.*mmcblk.*boot|mmcblk.*boot.*/force_ro'
hits=0
if grep -R -n -E -H "$pat" \
    --include='*.sh' "$ROOT/image/installer" "$ROOT/image/initramfs" 2>/dev/null
then
    hits=1
fi
if grep -R -n -E -H 'mmc extcsd|sunxi_sid|/dev/sid|efuse|of=.*boot0|force_ro' \
    "$ROOT/image/boot" 2>/dev/null
then
    hits=1
fi
# mmc write / mmc dev are the U-Boot boot0 step and may appear only in boot.cmd.
if grep -n -E 'mmc write|mmc dev' "$ROOT/image/boot/boot-emmc.cmd" 2>/dev/null; then
    hits=1
fi
if grep -R -n -E -H 'mmc write|mmc dev' --include='*.sh' \
    "$ROOT/image/installer" "$ROOT/image/initramfs" 2>/dev/null
then
    hits=1
fi
if [ "$hits" = 1 ]; then
    fail "never-list write"
fi
if ! grep -q 'mmc write' "$ROOT/image/boot/boot.cmd"; then
    fail "SD boot.cmd has no boot0 one-shot"
fi
if ! grep -q 'pf_emmc_boot0' "$ROOT/image/boot/boot-emmc.cmd"; then
    fail "boot-emmc.cmd does not mention the boot0 mode"
fi

# Dynamic: the helper refuses a device path and does not need the node to exist.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
if [ ! -f "$ROOT/image/installer/lib/emmc-write.sh" ]; then
    fail "emmc-write.sh missing"
fi
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
export PF_INSTALLER_TEST=1
export PF_LOG=/dev/null
export PF_EMMC_NODE=/dev/mmcblk2
if pf_emmc_user_path >/dev/null 2>&1; then
    fail "accepted /dev/mmcblk2"
fi
if [ -e /dev/mmcblk2 ]; then
    fail "/dev/mmcblk2 exists"
fi
T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
printf 'x\n' > "$T/real"
ln -s "$T/real" "$T/link"
export PF_EMMC_NODE=$T/link
if pf_emmc_user_path >/dev/null 2>&1; then
    fail "accepted a symlink"
fi
export PF_EMMC_NODE=$T/real
export PF_TEST_BLOCK_NODES=$T/real
if pf_emmc_user_path >/dev/null 2>&1; then
    fail "accepted a block-listed file"
fi
unset PF_TEST_BLOCK_NODES
export PF_EMMC_DEV=$T/real
got=$(pf_emmc_user_path) || fail "regular file refused"
if [ "$got" != "$T/real" ]; then
    fail "path $got"
fi

# The env path check refuses a mmcblk or /dev path and does not create it.
# This does not call the setter.
export PF_P1=$T/p1
mkdir -p "$PF_P1"
export PF_SD_ENV_FILE=$T/name-mmcblk-x/uboot.env
mkdir -p "$T/name-mmcblk-x"
if pf_emmc_boot0_env_path >/dev/null 2>"$T/req.err"; then
    fail "env path accepted a mmcblk path"
fi
if [ -e "$T/name-mmcblk-x/uboot.env" ]; then
    fail "env path created a mmcblk-named file"
fi
unset PF_SD_ENV_FILE
export PF_SD_ENV_FILE=/dev/mmcblk0p1/uboot.env
if pf_emmc_boot0_env_path >/dev/null 2>"$T/req.err"; then
    fail "env path accepted /dev/mmcblk0p1"
fi
unset PF_SD_ENV_FILE
if grep -n -E 'mmcblk.*boot|force_ro|extcsd|rpmb' \
    "$ROOT/image/installer/lib/sd-fw_env.config"
then
    fail "sd-fw_env.config names a hardware boot partition"
fi

echo "test_no_never_list ok"
