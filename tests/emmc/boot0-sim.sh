#!/bin/sh
# Test double for the one-shot U-Boot boot0 step. Copies a regular file onto
# PF_BOOT0_NODE at offset 0 and zeros the tail. Refuses device paths.
# Linux installer code must not write boot0 itself. This script is the test.
set -eu
src=${1:-${PF_EMMC_BOOT0_IMAGE:-}}
dest=${PF_BOOT0_NODE:-}
if [ -z "$src" ] || [ -z "$dest" ]; then
    printf '%s\n' "boot0-sim: missing image or node" >&2
    exit 1
fi
case "$dest" in
    /dev|/dev/*|*mmcblk*)
        printf '%s\n' "boot0-sim: refuse device path" >&2
        exit 1
        ;;
esac
if [ -L "$dest" ] || [ -b "$dest" ] || [ ! -f "$dest" ]; then
    printf '%s\n' "boot0-sim: refuse non-file" >&2
    exit 1
fi
if [ -L "$src" ] || [ ! -f "$src" ]; then
    printf '%s\n' "boot0-sim: bad image" >&2
    exit 1
fi
# Simulated mmc write failure: leave the node untouched. Default copy is unchanged.
if [ "${PF_MMC_WRITE_FAIL:-}" = 1 ]; then
    printf '%s\n' "boot0-sim: write failed" >&2
    exit 1
fi
if [ -n "${PF_EMMC_BOOT0_SIM_MARK:-}" ]; then
    : > "$PF_EMMC_BOOT0_SIM_MARK"
fi
_len=$(stat -c %s "$src")
_dest_len=$(stat -c %s "$dest")
dd if="$src" of="$dest" bs=4096 conv=notrunc status=none
if [ "$_dest_len" -gt "$_len" ]; then
    dd if=/dev/zero of="$dest" bs=1 seek="$_len" count=$((_dest_len - _len)) conv=notrunc status=none
fi
if [ -n "${PF_BOOT0_SIM_READBACK:-}" ]; then
    case "$PF_BOOT0_SIM_READBACK" in
        /dev|/dev/*|*mmcblk*)
            printf '%s\n' "boot0-sim: refuse device path" >&2
            exit 1
            ;;
    esac
    if [ -L "$PF_BOOT0_SIM_READBACK" ] || [ -b "$PF_BOOT0_SIM_READBACK" ]; then
        printf '%s\n' "boot0-sim: refuse non-file" >&2
        exit 1
    fi
    if [ -e "$PF_BOOT0_SIM_READBACK" ] && [ ! -f "$PF_BOOT0_SIM_READBACK" ]; then
        printf '%s\n' "boot0-sim: refuse non-file" >&2
        exit 1
    fi
    dd if="$dest" of="$PF_BOOT0_SIM_READBACK" bs=4096 status=none
    if [ "${PF_BOOT0_SIM_MISMATCH:-}" = 1 ]; then
        _flip=$(dd if="$PF_BOOT0_SIM_READBACK" bs=1 count=1 status=none)
        if [ "$_flip" = X ]; then
            printf 'Y'
        else
            printf 'X'
        fi | dd of="$PF_BOOT0_SIM_READBACK" bs=1 count=1 conv=notrunc status=none
    fi
fi
exit 0
