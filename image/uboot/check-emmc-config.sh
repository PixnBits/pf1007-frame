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

# Name each banned token. The fixed command must not contain any of them.
# "mmc 0" and "mmc0" are the SD device. "sd" is a substring check; the
# fixed command in emmc-bootcmd.txt does not contain it.
forbid_boot() {
    _what=$1
    _val=$2
    for _bad in distro_bootcmd boot_targets "mmc 0" mmc0 sd usb pxe dhcp tftp fel bootcmd_; do
        case "$_val" in
            *"$_bad"*) note "${_what} contains forbidden '${_bad}'" ;;
        esac
    done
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

# arch/arm/Kconfig implies DISTRO_DEFAULTS. That selects the distro boot
# command and, via BOOT_DEFAULTS, DOS_PARTITION. The fixed bootcmd does not
# use distro_bootcmd. boot_targets still lives in sunxi-common.h.
req_not_set CONFIG_DISTRO_DEFAULTS "boot/Kconfig:1156; fixed eMMC bootcmd has no SD or network fallback"

# image/uboot/emmc-bootcmd.txt is the only copy of the built-in bootcmd.
# boot-emmc.cmd uses ${devtype} ${devnum}:${distro_bootpart} and does not
# set them (image/boot/boot-emmc.cmd:38). docs/EMMC-UBOOT-CONTRACT.md: the
# eMMC command loads only mmc 1:1 /boot.scr. Hush && skips source when load
# fails (common/cli_hush.c:1913-1915). Nothing follows that command.
_here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
_boot_want=$(cat "$_here/emmc-bootcmd.txt")
if [ -z "$_boot_want" ]; then
    note "image/uboot/emmc-bootcmd.txt is empty"
fi
req_y CONFIG_USE_BOOTCOMMAND "boot/Kconfig:1941; fixed eMMC bootcmd"
_boot=$(cfg_val CONFIG_BOOTCOMMAND)
if [ "${_boot#\"}" != "$_boot" ] && [ "${_boot%\"}" != "$_boot" ]; then
    _boot=${_boot#\"}
    _boot=${_boot%\"}
fi
if [ -z "$_boot" ]; then
    note "CONFIG_BOOTCOMMAND must equal image/uboot/emmc-bootcmd.txt; missing"
else
    if [ "$_boot" != "$_boot_want" ]; then
        note "CONFIG_BOOTCOMMAND must equal image/uboot/emmc-bootcmd.txt; got ${_boot}"
    fi
    forbid_boot "CONFIG_BOOTCOMMAND" "$_boot"
fi

# boot-emmc.cmd:59 bootz. load is CMD_FS_GENERIC (cmd/Kconfig:2843).
# p1 is ext4 (CMD_EXT4 selects FS_EXT4). source is cmd/Kconfig:1811.
# load mmc needs CMD_MMC (cmd/Kconfig:1427; arch/arm/Kconfig:1201).
req_y CONFIG_CMD_FS_GENERIC "load; cmd/Kconfig:2843; image/boot/boot-emmc.cmd:38"
req_y CONFIG_CMD_EXT4 "ext4 p1; cmd/Kconfig:2818"
req_y CONFIG_FS_EXT4 "fs/ext4/Kconfig:1; load of /boot.scr and slot files"
req_y CONFIG_CMD_SOURCE "source; cmd/Kconfig:1811; image/uboot/emmc-bootcmd.txt"
req_y CONFIG_CMD_MMC "load mmc; cmd/Kconfig:1427"
req_y CONFIG_CMD_BOOTZ "image/boot/boot-emmc.cmd:59; cmd/Kconfig:361"
# disk/Kconfig:64 defaults DOS_PARTITION y only if BOOT_DEFAULTS.
# eMMC p1 is an MBR partition (docs/EMMC-INSTALL.md). load mmc 1:1 needs it.
req_y CONFIG_DOS_PARTITION "disk/Kconfig:62; load mmc 1:1"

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

# env/Kconfig:812 ENV_WRITEABLE_LIST; env/flags.c:553-563 H_EXTERNAL.
# ENV_APPEND is selected by WRITEABLE_LIST (env/Kconfig:814).
req_y CONFIG_ENV_WRITEABLE_LIST "env/Kconfig:812; stored env must not override bootcmd"
req_y CONFIG_ENV_APPEND "env/Kconfig:804; selected by ENV_WRITEABLE_LIST"

# cmd/Kconfig:1842 CMD_NET, 1850 CMD_BOOTP, 2039 CMD_NFS, 2112 CMD_DHCP,
# 2160 CMD_TFTPBOOT, 2216 CMD_PXE. boot-emmc.cmd does not use them.
req_not_set CONFIG_CMD_NET "cmd/Kconfig:1842; eMMC boot has no network fallback"
req_not_set CONFIG_CMD_PXE "cmd/Kconfig:2216; include/configs/sunxi-common.h:199"
req_not_set CONFIG_CMD_BOOTP "cmd/Kconfig:1850"
req_not_set CONFIG_CMD_TFTPBOOT "cmd/Kconfig:2160"
req_not_set CONFIG_CMD_DHCP "cmd/Kconfig:2112; include/configs/sunxi-common.h:205"
req_not_set CONFIG_CMD_NFS "cmd/Kconfig:2039"

# Static writeable list. CFG_ENV_FLAGS_LIST_STATIC is a C define, not a
# Kconfig symbol. image/uboot/emmc-env-flags.h is -include'd for eMMC only.
_flags=$_here/emmc-env-flags.h
if [ -L "$_flags" ] || [ ! -f "$_flags" ]; then
    note "image/uboot/emmc-env-flags.h missing"
else
    if ! grep -q 'CFG_ENV_FLAGS_LIST_STATIC' "$_flags"; then
        note "emmc-env-flags.h must define CFG_ENV_FLAGS_LIST_STATIC"
    fi
    if ! grep -q 'boot_slot:sw' "$_flags" \
        || ! grep -q 'bootcount:sw' "$_flags" \
        || ! grep -q 'upgrade_available:sw' "$_flags" \
        || ! grep -q 'rollback:sw' "$_flags"; then
        note "emmc-env-flags.h must list boot_slot, bootcount, upgrade_available, rollback as :sw"
    fi
    if grep -E -q '(^|[,\" ])bootcmd:' "$_flags" \
        || grep -E -q '(^|[,\" ])preboot:' "$_flags" \
        || grep -E -q '(^|[,\" ])bootlimit:' "$_flags" \
        || grep -E -q '(^|[,\" ])altbootcmd:' "$_flags" \
        || grep -E -q '(^|[,\" ])pf_try:' "$_flags"; then
        note "emmc-env-flags.h must not list bootcmd, preboot, bootlimit, altbootcmd, or pf_try"
    fi
fi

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
elif [ -z "$_off" ]; then
    # Missing is not 0. The sunxi default is 0x10 (common/spl/Kconfig:601),
    # so SECTOR 0x50 with no OFFSET line would load 0x60.
    note "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET must be set (missing is not 0; sunxi default 0x10; common/spl/Kconfig:601)"
else
    _sec_n=$(hex_norm "$_sec")
    _off_n=$(hex_norm "$_off")
    case "${_sec_n}+${_off_n}" in
        40+10|50+0) ;;
        *)
            note "SPL user-area U-Boot sector must be 0x50 (SECTOR $_sec + DATA_PART_OFFSET $_off; accepted 0x40+0x10 or 0x50+0; docs/EMMC-INSTALL.md:51-52; common/spl/spl_mmc.c:407-409)"
            ;;
    esac
fi

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "check-emmc-config ok"
