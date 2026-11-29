#!/bin/sh
# Fail unless the eMMC U-Boot .config matches the layout contract.
# Host-runnable POSIX sh. No docker. Names every problem, then exits.
# Usage: check-emmc-config.sh <dotconfig>
set -eu

if [ $# -ne 1 ]; then
    echo "usage: check-emmc-config.sh <dotconfig>" >&2
    exit 2
fi
cfg=$1
if [ -L "$cfg" ] || [ ! -f "$cfg" ]; then
    echo "check-emmc-config: need a regular file: $cfg" >&2
    exit 1
fi

fail=0
note() {
    printf '%s\n' "check-emmc-config: $*" >&2
    fail=1
}

# Lowercase hex digits and drop a leading 0x plus leading zeros.
hex_norm() {
    _h=$(printf '%s' "$1" | tr 'ABCDEF' 'abcdef')
    case "$_h" in
        0x*) _h=${_h#0x} ;;
    esac
    _h=$(printf '%s' "$_h" | sed 's/^0*//')
    [ -n "$_h" ] || _h=0
    printf '%s' "$_h"
}

hex_eq() {
    [ "$(hex_norm "$1")" = "$(hex_norm "$2")" ]
}

# Exact CONFIG_FOO=value line.
has_line() {
    grep -qx "$1" "$cfg"
}

# Value after CONFIG_FOO=, empty if missing or "is not set".
cfg_val() {
    _sym=$1
    _line=$(grep -E "^${_sym}=" "$cfg" | head -n 1 || true)
    if [ -z "$_line" ]; then
        printf ''
        return 0
    fi
    printf '%s' "${_line#*=}"
}

req_y() {
    _sym=$1
    _why=$2
    if ! has_line "${_sym}=y"; then
        note "${_sym}=y required ($_why)"
    fi
}

req_not_set() {
    _sym=$1
    _why=$2
    _v=$(cfg_val "$_sym")
    if [ -n "$_v" ] && [ "$_v" != n ]; then
        note "${_sym} must not be set ($_why); got ${_sym}=$_v"
    fi
}

req_eq() {
    _sym=$1
    _want=$2
    _why=$3
    _v=$(cfg_val "$_sym")
    if [ -z "$_v" ]; then
        note "${_sym}=${_want} required ($_why); missing"
        return 0
    fi
    if [ "$_v" != "$_want" ]; then
        note "${_sym}=${_want} required ($_why); got ${_sym}=$_v"
    fi
}

req_hex() {
    _sym=$1
    _want=$2
    _why=$3
    _v=$(cfg_val "$_sym")
    if [ -z "$_v" ]; then
        note "${_sym}=${_want} required ($_why); missing"
        return 0
    fi
    if ! hex_eq "$_v" "$_want"; then
        note "${_sym}=${_want} required ($_why); got ${_sym}=$_v"
    fi
}

# docs/EMMC-UBOOT-CONTRACT.md section 4: CONFIG_ENV_IS_IN_MMC=y
req_y CONFIG_ENV_IS_IN_MMC "docs/EMMC-UBOOT-CONTRACT.md:143"

# board/sunxi/board.c:152-155: on MMC boot, FAT at prio 0 beats MMC.
# env/Kconfig:113 default y if ARCH_SUNXI && MMC.
req_not_set CONFIG_ENV_IS_IN_FAT "board/sunxi/board.c:152-155; env/Kconfig:113"
req_not_set CONFIG_ENV_IS_IN_EXT4 "env/Kconfig:120; not an env location for this layout"
# board/sunxi/board.c:146-147: NOWHERE is exclusive.
req_not_set CONFIG_ENV_IS_NOWHERE "board/sunxi/board.c:146-147"
# board/sunxi/board.c:186: UBI is the prio-0 fallback if FAT is off.
req_not_set CONFIG_ENV_IS_IN_UBI "board/sunxi/board.c:186"

# image/update/fw_env.config:5-6; docs/EMMC-INSTALL.md:51-53
# board/sunxi/board.c:524-534: BOOT_DEVICE_MMC2 -> 1; index is FEL/RAM fallback.
req_eq CONFIG_ENV_MMC_DEVICE_INDEX 1 "image/update/fw_env.config:5; board/sunxi/board.c:530-533"
req_hex CONFIG_ENV_OFFSET 0xF0000 "docs/EMMC-UBOOT-CONTRACT.md:145; image/update/fw_env.config:5"
req_hex CONFIG_ENV_OFFSET_REDUND 0xF8000 "docs/EMMC-UBOOT-CONTRACT.md:146; image/update/fw_env.config:6"
req_hex CONFIG_ENV_SIZE 0x8000 "docs/EMMC-UBOOT-CONTRACT.md:147; sunxi default 0x10000 overlaps the copy"
req_y CONFIG_ENV_REDUNDANT "docs/EMMC-UBOOT-CONTRACT.md:144"

# env/Kconfig:719-728 default 0 is the user area. Non-zero is a HW boot partition.
_hw=$(cfg_val CONFIG_ENV_MMC_EMMC_HW_PARTITION)
if [ -n "$_hw" ] && [ "$_hw" != 0 ]; then
    note "CONFIG_ENV_MMC_EMMC_HW_PARTITION must be unset or 0 (docs/EMMC-UBOOT-CONTRACT.md:148); got $_hw"
fi
req_not_set CONFIG_ENV_MMC_USE_SW_PARTITION "env/Kconfig:730; user-area raw offsets"
req_not_set CONFIG_ENV_OFFSET_RELATIVE_END "env/Kconfig:612; offsets are absolute"
req_not_set CONFIG_ENV_OFFSET_REDUND_RELATIVE_END "env/Kconfig:636; offsets are absolute"

# docs/EMMC-UBOOT-CONTRACT.md:149; env/Kconfig:745-752
req_not_set CONFIG_ENV_MMC_USE_DT "docs/EMMC-UBOOT-CONTRACT.md:149; env/Kconfig:745"

# image/boot/boot-emmc.cmd:4-5; docs/EMMC-UBOOT-CONTRACT.md:142
req_not_set CONFIG_BOOTCOUNT_LIMIT "image/boot/boot-emmc.cmd:4-5; docs/EMMC-UBOOT-CONTRACT.md:142"

# boot-emmc.cmd rollback: saveenv (25,28), setexpr (24), itest (30), run (31).
# cmd/Kconfig:697 CMD_SAVEENV, 1817 CMD_SETEXPR, 1805 CMD_ITEST, 566 CMD_RUN.
# if/elif/fi needs hush (cmd/Kconfig:14).
req_y CONFIG_CMD_SAVEENV "image/boot/boot-emmc.cmd:25; cmd/Kconfig:697"
req_y CONFIG_CMD_SETEXPR "image/boot/boot-emmc.cmd:24; cmd/Kconfig:1817"
req_y CONFIG_CMD_ITEST "image/boot/boot-emmc.cmd:30; cmd/Kconfig:1805"
req_y CONFIG_CMD_RUN "image/boot/boot-emmc.cmd:31; cmd/Kconfig:566"
req_y CONFIG_HUSH_PARSER "image/boot/boot-emmc.cmd:7-34 elif/fi; cmd/Kconfig:14"
req_y CONFIG_CMD_EDITENV "cmd/Kconfig:686; env commands for setenv/editenv"

# docs/EMMC-UBOOT-CONTRACT.md:139
req_eq CONFIG_BOOTDELAY -2 "docs/EMMC-UBOOT-CONTRACT.md:139; boot/Kconfig:1548"

# docs/EMMC-UBOOT-CONTRACT.md:140-141
req_not_set CONFIG_CMD_FASTBOOT "docs/EMMC-UBOOT-CONTRACT.md:140; cmd/Kconfig:1160"
req_not_set CONFIG_CMD_USB_MASS_STORAGE "docs/EMMC-UBOOT-CONTRACT.md:140; cmd/Kconfig:1741"
req_not_set CONFIG_SUPPORT_EMMC_BOOT "docs/EMMC-UBOOT-CONTRACT.md:141; drivers/mmc/Kconfig:138"

# Same hash commands as the SD build (image/ubuild-inner.sh:38).
req_y CONFIG_CMD_HASH "image/ubuild-inner.sh:38; cmd/Kconfig:2683"
req_y CONFIG_SHA256 "image/ubuild-inner.sh:38; lib/Kconfig:574"
req_y CONFIG_HASH_VERIFY "image/ubuild-inner.sh:38; cmd/Kconfig:2706"

# User-area U-Boot proper is at 40 KiB = sector 0x50 (docs/EMMC-INSTALL.md:51-52).
# common/spl/Kconfig:584 SECTOR default 0x40 if ARCH_SUNXI.
# common/spl/Kconfig:601 DATA_PART_OFFSET default 0x10 if ARCH_SUNXI.
# common/spl/spl_mmc.c:407-409 adds the offset when part==0.
# Setting SECTOR=0x50 would load 0x60 on the user area.
# User-area load sector is SECTOR + DATA_PART_OFFSET (part==0).
# Documented pairs that equal 0x50: 0x40+0x10 (sunxi default) or 0x50+0.
_sec=$(cfg_val CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR)
_off=$(cfg_val CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET)
if ! has_line "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_SECTOR=y"; then
    note "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_SECTOR=y required (common/spl/Kconfig:561)"
elif [ -z "$_sec" ]; then
    note "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR required (docs/EMMC-INSTALL.md:51-52; common/spl/Kconfig:584); missing"
else
    _sec_n=$(hex_norm "$_sec")
    if [ -n "$_off" ]; then
        _off_n=$(hex_norm "$_off")
    else
        _off_n=0
    fi
    case "${_sec_n}+${_off_n}" in
        40+10|50+0) ;;
        *)
            note "SPL user-area U-Boot sector must be 0x50 (SECTOR $_sec + DATA_PART_OFFSET ${_off:-0}; docs/EMMC-INSTALL.md:51-52; common/spl/spl_mmc.c:407-409)"
            ;;
    esac
fi

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "check-emmc-config ok"
