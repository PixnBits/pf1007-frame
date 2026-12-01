#!/bin/sh
# Fail unless the compiled eMMC U-Boot default environment boots only the
# eMMC p1 script. Host-runnable POSIX sh. No docker.
# Usage: check-emmc-env.sh <env-file>
# The file is one key=value per line, as printed by tools/printinitialenv
# (u-boot-initial-env). include/generated/env.txt is the board .env, which
# this board does not have; it is not this check.
set -eu

if [ $# -ne 1 ]; then
    echo "usage: check-emmc-env.sh <env-file>" >&2
    exit 2
fi
env=$1
if [ -L "$env" ] || [ ! -f "$env" ]; then
    echo "check-emmc-env: need a regular file: $env" >&2
    exit 1
fi

fail=0
note() {
    printf '%s\n' "check-emmc-env: $*" >&2
    fail=1
}

# Same banned tokens as check-emmc-config.sh. Applied only to the bootcmd
# value. leftover boot_targets is checked exactly below.
forbid_boot() {
    _val=$1
    for _bad in distro_bootcmd boot_targets "mmc 0" mmc0 sd usb pxe dhcp tftp fel bootcmd_; do
        case "$_val" in
            *"$_bad"*) note "bootcmd contains forbidden '${_bad}'" ;;
        esac
    done
}

# sunxi-common.h BOOT_TARGET_DEVICES: FEL always, MMC_AUTO when SLOT_EXTRA,
# PXE/DHCP only when those commands are on. With CMD_PXE/CMD_DHCP off the
# compiled string is "fel mmc_auto " (trailing space from BOOTENV_DEV_NAME).
BOOT_TARGETS_WANT='fel mmc_auto '

_here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
_boot_want=$(cat "$_here/emmc-bootcmd.txt")
if [ -z "$_boot_want" ]; then
    note "image/uboot/emmc-bootcmd.txt is empty"
fi

boot_n=0
boot_val=
targets_n=0
targets_val=
while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
        bootcmd=*)
            boot_n=$((boot_n + 1))
            boot_val=${line#bootcmd=}
            ;;
        preboot=*)
            note "preboot is set (${line})"
            ;;
        boot_targets=*)
            targets_n=$((targets_n + 1))
            targets_val=${line#boot_targets=}
            ;;
    esac
done < "$env"

if [ "$boot_n" -eq 0 ]; then
    note "bootcmd line missing"
else
    if [ "$boot_n" -ne 1 ]; then
        note "duplicate bootcmd line (${boot_n}); a later line overrides (lib/hashtable.c ENV_ENTER)"
    elif [ "$boot_val" != "$_boot_want" ]; then
        note "bootcmd must equal image/uboot/emmc-bootcmd.txt; got ${boot_val}"
    fi
    # Also when the value matches. A poisoned emmc-bootcmd.txt must fail.
    forbid_boot "$boot_val"
fi

if [ "$targets_n" -eq 0 ]; then
    note "boot_targets line missing"
elif [ "$targets_n" -ne 1 ]; then
    note "duplicate boot_targets line (${targets_n})"
elif [ "$targets_val" != "$BOOT_TARGETS_WANT" ]; then
    note "boot_targets must be exactly '${BOOT_TARGETS_WANT}'; got ${targets_val}"
fi
# Word check even when the exact string matches, so a drifted want fails.
for _bad in pxe dhcp tftp usb sd; do
    for _word in $targets_val; do
        if [ "$_word" = "$_bad" ]; then
            note "boot_targets contains forbidden '${_bad}'"
        fi
    done
done

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "check-emmc-env ok"
