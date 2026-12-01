#!/bin/sh
# Mutation tests for image/uboot/check-emmc-config.sh. No docker, no network,
# no block device. mktemp under ${TMPDIR:-/tmp}.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CHECK=$ROOT/image/uboot/check-emmc-config.sh
BOOT=$(cat "$ROOT/image/uboot/emmc-bootcmd.txt")
if [ -z "$BOOT" ]; then
    printf '%s\n' "test_emmc_config_check: emmc-bootcmd.txt is empty" >&2
    exit 1
fi
# The fragment and the txt file are the two copies. They must match.
_frag=$(grep -E '^CONFIG_BOOTCOMMAND=' "$ROOT/image/uboot/emmc.config" || true)
_frag=${_frag#CONFIG_BOOTCOMMAND=}
if [ "${_frag#\"}" != "$_frag" ] && [ "${_frag%\"}" != "$_frag" ]; then
    _frag=${_frag#\"}
    _frag=${_frag%\"}
fi
if [ "$_frag" != "$BOOT" ]; then
    printf '%s\n' "test_emmc_config_check: emmc.config BOOTCOMMAND drifted from emmc-bootcmd.txt" >&2
    printf '%s\n' "fragment: $_frag" >&2
    printf '%s\n' "txt: $BOOT" >&2
    exit 1
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-cfg.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_emmc_config_check: $*" >&2
    exit 1
}

# Known-good synthetic .config covering every line the checker requires.
cat > "$T/good.config" << 'EOF'
CONFIG_ENV_IS_IN_MMC=y
# CONFIG_ENV_IS_IN_FAT is not set
# CONFIG_ENV_IS_IN_EXT4 is not set
# CONFIG_ENV_IS_NOWHERE is not set
# CONFIG_ENV_IS_IN_UBI is not set
CONFIG_ENV_MMC_DEVICE_INDEX=1
CONFIG_ENV_OFFSET=0xF0000
CONFIG_ENV_OFFSET_REDUND=0xF8000
CONFIG_ENV_SIZE=0x8000
CONFIG_ENV_REDUNDANT=y
CONFIG_ENV_MMC_EMMC_HW_PARTITION=0
# CONFIG_ENV_MMC_USE_DT is not set
# CONFIG_ENV_MMC_USE_SW_PARTITION is not set
# CONFIG_BOOTCOUNT_LIMIT is not set
CONFIG_CMD_SAVEENV=y
CONFIG_CMD_SETEXPR=y
CONFIG_CMD_ITEST=y
CONFIG_CMD_RUN=y
CONFIG_HUSH_PARSER=y
CONFIG_CMD_EDITENV=y
CONFIG_BOOTDELAY=-2
# CONFIG_CMD_FASTBOOT is not set
# CONFIG_CMD_USB_MASS_STORAGE is not set
# CONFIG_SUPPORT_EMMC_BOOT is not set
CONFIG_CMD_HASH=y
CONFIG_SHA256=y
CONFIG_HASH_VERIFY=y
CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_SECTOR=y
CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x40
CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x10
CONFIG_USE_BOOTCOMMAND=y
CONFIG_CMD_FS_GENERIC=y
CONFIG_CMD_EXT4=y
CONFIG_FS_EXT4=y
CONFIG_CMD_SOURCE=y
CONFIG_CMD_MMC=y
CONFIG_CMD_BOOTZ=y
CONFIG_DOS_PARTITION=y
CONFIG_ENV_WRITEABLE_LIST=y
CONFIG_ENV_APPEND=y
# CONFIG_CMD_NET is not set
# CONFIG_CMD_PXE is not set
# CONFIG_CMD_BOOTP is not set
# CONFIG_CMD_TFTPBOOT is not set
# CONFIG_CMD_DHCP is not set
# CONFIG_CMD_NFS is not set
EOF
printf 'CONFIG_BOOTCOMMAND="%s"\n' "$BOOT" >> "$T/good.config"

if ! "$CHECK" "$T/good.config" >"$T/good.out" 2>"$T/good.err"; then
    cat "$T/good.err" >&2
    fail "known-good .config was rejected"
fi

# Stored-env guard. check-emmc-config.sh req_y both of these. The mutant
# loop below must keep catching a deleted line and an unset line for each.
for _sym in CONFIG_ENV_WRITEABLE_LIST CONFIG_ENV_APPEND; do
    if ! grep -qx "${_sym}=y" "$T/good.config"; then
        fail "known-good .config missing ${_sym}=y"
    fi
done
echo "ok CONFIG_ENV_WRITEABLE_LIST=y CONFIG_ENV_APPEND=y"

# CFG_ENV_FLAGS_LIST_STATIC is the eMMC -include list. Stored bootcmd stays off it.
_flags_list='boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw'
if ! grep -q 'CFG_ENV_FLAGS_LIST_STATIC' "$ROOT/image/uboot/emmc-env-flags.h"; then
    fail "emmc-env-flags.h missing CFG_ENV_FLAGS_LIST_STATIC"
fi
if ! grep -q "$_flags_list" "$ROOT/image/uboot/emmc-env-flags.h"; then
    fail "emmc-env-flags.h static list is not $_flags_list"
fi
for _bad in bootcmd preboot bootlimit altbootcmd pf_try; do
    if grep -E -q "(^|[,\" ])${_bad}:" "$ROOT/image/uboot/emmc-env-flags.h"; then
        fail "emmc-env-flags.h lists ${_bad}"
    fi
done
echo "ok flags list $_flags_list"

# A previous image-uboot may have left a real .config. make test does not
# rebuild U-Boot to create one. When the file is there, check that too.
_built=$ROOT/out/build/uboot-emmc/.config
if [ -f "$_built" ] && [ ! -L "$_built" ]; then
    if ! "$CHECK" "$_built" >"$T/built.out" 2>"$T/built.err"; then
        cat "$T/built.err" >&2
        fail "built uboot-emmc .config was rejected"
    fi
    for _sym in CONFIG_ENV_WRITEABLE_LIST CONFIG_ENV_APPEND; do
        if ! grep -qx "${_sym}=y" "$_built"; then
            fail "built .config missing ${_sym}=y"
        fi
    done
    echo "ok built uboot-emmc .config"
fi

# SECTOR 0x50 with an explicit OFFSET of 0 is the other accepted pair.
sed \
    -e 's|^CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x40$|CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x50|' \
    -e 's|^CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x10$|CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x0|' \
    "$T/good.config" > "$T/pair50.config"
if ! "$CHECK" "$T/pair50.config" >"$T/pair50.out" 2>"$T/pair50.err"; then
    cat "$T/pair50.err" >&2
    fail "SECTOR=0x50 with explicit OFFSET=0x0 was rejected"
fi
sed \
    's|^CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x0$|CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0|' \
    "$T/pair50.config" > "$T/pair50b.config"
if ! "$CHECK" "$T/pair50b.config" >"$T/pair50b.out" 2>"$T/pair50b.err"; then
    cat "$T/pair50b.err" >&2
    fail "SECTOR=0x50 with explicit OFFSET=0 was rejected"
fi

caught=0
total=0
survived=

run_mut() {
    _name=$1
    _file=$2
    total=$((total + 1))
    set +e
    "$CHECK" "$_file" >"$T/mut.out" 2>"$T/mut.err"
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        survived="$survived $_name"
        printf '%s\n' "SURVIVED $_name" >&2
        return 0
    fi
    caught=$((caught + 1))
}

delete_line() {
    _pat=$1
    _out=$2
    grep -v -x -F "$_pat" "$T/good.config" > "$_out"
}

replace_line() {
    _old=$1
    _new=$2
    _out=$3
    sed "s|^${_old}\$|${_new}|" "$T/good.config" > "$_out"
}

# Required =y: delete the line, flip y -> not set.
# CONFIG_ENV_WRITEABLE_LIST and CONFIG_ENV_APPEND are the stored-env guard.
for _sym in \
    CONFIG_ENV_IS_IN_MMC \
    CONFIG_ENV_REDUNDANT \
    CONFIG_CMD_SAVEENV \
    CONFIG_CMD_SETEXPR \
    CONFIG_CMD_ITEST \
    CONFIG_CMD_RUN \
    CONFIG_HUSH_PARSER \
    CONFIG_CMD_EDITENV \
    CONFIG_CMD_HASH \
    CONFIG_SHA256 \
    CONFIG_HASH_VERIFY \
    CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_SECTOR \
    CONFIG_USE_BOOTCOMMAND \
    CONFIG_CMD_FS_GENERIC \
    CONFIG_CMD_EXT4 \
    CONFIG_FS_EXT4 \
    CONFIG_CMD_SOURCE \
    CONFIG_CMD_MMC \
    CONFIG_CMD_BOOTZ \
    CONFIG_DOS_PARTITION \
    CONFIG_ENV_WRITEABLE_LIST \
    CONFIG_ENV_APPEND
do
    delete_line "${_sym}=y" "$T/del.config"
    run_mut "delete ${_sym}=y" "$T/del.config"
    replace_line "${_sym}=y" "# ${_sym} is not set" "$T/flip.config"
    run_mut "unset $_sym" "$T/flip.config"
done

# Required values: delete, wrong value.
delete_line "CONFIG_ENV_MMC_DEVICE_INDEX=1" "$T/del.config"
run_mut "delete CONFIG_ENV_MMC_DEVICE_INDEX" "$T/del.config"
replace_line "CONFIG_ENV_MMC_DEVICE_INDEX=1" "CONFIG_ENV_MMC_DEVICE_INDEX=0" "$T/val.config"
run_mut "CONFIG_ENV_MMC_DEVICE_INDEX=0" "$T/val.config"

delete_line "CONFIG_ENV_OFFSET=0xF0000" "$T/del.config"
run_mut "delete CONFIG_ENV_OFFSET" "$T/del.config"
replace_line "CONFIG_ENV_OFFSET=0xF0000" "CONFIG_ENV_OFFSET=0xE0000" "$T/val.config"
run_mut "CONFIG_ENV_OFFSET=0xE0000" "$T/val.config"

delete_line "CONFIG_ENV_OFFSET_REDUND=0xF8000" "$T/del.config"
run_mut "delete CONFIG_ENV_OFFSET_REDUND" "$T/del.config"
replace_line "CONFIG_ENV_OFFSET_REDUND=0xF8000" "CONFIG_ENV_OFFSET_REDUND=0xE0000" "$T/val.config"
run_mut "CONFIG_ENV_OFFSET_REDUND=0xE0000" "$T/val.config"

delete_line "CONFIG_ENV_SIZE=0x8000" "$T/del.config"
run_mut "delete CONFIG_ENV_SIZE" "$T/del.config"
replace_line "CONFIG_ENV_SIZE=0x8000" "CONFIG_ENV_SIZE=0x10000" "$T/val.config"
run_mut "CONFIG_ENV_SIZE=0x10000" "$T/val.config"

delete_line "CONFIG_BOOTDELAY=-2" "$T/del.config"
run_mut "delete CONFIG_BOOTDELAY" "$T/del.config"
replace_line "CONFIG_BOOTDELAY=-2" "CONFIG_BOOTDELAY=2" "$T/val.config"
run_mut "CONFIG_BOOTDELAY=2" "$T/val.config"

delete_line "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x40" "$T/del.config"
run_mut "delete CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR" "$T/del.config"
# 0x50 + DATA_PART_OFFSET 0x10 loads 0x60.
replace_line "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x40" "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x50" "$T/val.config"
run_mut "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x50" "$T/val.config"

delete_line "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x10" "$T/del.config"
run_mut "delete DATA_PART_OFFSET" "$T/del.config"
run_mut "SECTOR=0x40 with OFFSET deleted" "$T/del.config"
replace_line "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x10" "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x0" "$T/val.config"
run_mut "DATA_PART_OFFSET=0x0" "$T/val.config"
run_mut "OFFSET=0x0 with SECTOR=0x40" "$T/val.config"
replace_line "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x10" "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x20" "$T/val.config"
run_mut "DATA_PART_OFFSET=0x20" "$T/val.config"
# SECTOR 0x50 and no OFFSET line. Missing must not be read as 0.
grep -v -x -F "CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_DATA_PART_OFFSET=0x10" "$T/good.config" \
    | sed 's|^CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x40$|CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x50|' \
    > "$T/val.config"
run_mut "SECTOR=0x50 with OFFSET deleted" "$T/val.config"

replace_line "CONFIG_ENV_MMC_EMMC_HW_PARTITION=0" "CONFIG_ENV_MMC_EMMC_HW_PARTITION=1" "$T/val.config"
run_mut "CONFIG_ENV_MMC_EMMC_HW_PARTITION=1" "$T/val.config"

# Required not-set: flip to y.
for _sym in \
    CONFIG_ENV_IS_IN_FAT \
    CONFIG_ENV_IS_IN_EXT4 \
    CONFIG_ENV_IS_NOWHERE \
    CONFIG_ENV_IS_IN_UBI \
    CONFIG_ENV_MMC_USE_DT \
    CONFIG_ENV_MMC_USE_SW_PARTITION \
    CONFIG_BOOTCOUNT_LIMIT \
    CONFIG_CMD_FASTBOOT \
    CONFIG_CMD_USB_MASS_STORAGE \
    CONFIG_SUPPORT_EMMC_BOOT \
    CONFIG_CMD_NET \
    CONFIG_CMD_PXE \
    CONFIG_CMD_BOOTP \
    CONFIG_CMD_TFTPBOOT \
    CONFIG_CMD_DHCP \
    CONFIG_CMD_NFS
do
    replace_line "# ${_sym} is not set" "${_sym}=y" "$T/flip.config"
    run_mut "enable $_sym" "$T/flip.config"
done

cp "$T/good.config" "$T/flip.config"
printf '%s\n' 'CONFIG_DISTRO_DEFAULTS=y' >> "$T/flip.config"
run_mut "enable CONFIG_DISTRO_DEFAULTS" "$T/flip.config"

set_boot() {
    _val=$1
    _out=$2
    grep -v -E '^CONFIG_BOOTCOMMAND=' "$T/good.config" > "$_out"
    printf 'CONFIG_BOOTCOMMAND="%s"\n' "$_val" >> "$_out"
}

set_boot "run distro_bootcmd" "$T/val.config"
run_mut "BOOTCOMMAND=run distro_bootcmd" "$T/val.config"
grep -v -E '^CONFIG_BOOTCOMMAND=' "$T/good.config" > "$T/del.config"
run_mut "delete CONFIG_BOOTCOMMAND" "$T/del.config"
set_boot "$(printf '%s' "$BOOT" | sed 's/mmc 1:1/mmc 0:1/')" "$T/val.config"
run_mut "bootcmd mmc 0" "$T/val.config"
set_boot "${BOOT}; mmc dev mmc0" "$T/val.config"
run_mut "bootcmd mmc0" "$T/val.config"
set_boot "${BOOT}; usb start" "$T/val.config"
run_mut "bootcmd usb" "$T/val.config"
set_boot "${BOOT}; pxe get" "$T/val.config"
run_mut "bootcmd pxe" "$T/val.config"
set_boot "${BOOT}; dhcp" "$T/val.config"
run_mut "bootcmd dhcp" "$T/val.config"
set_boot "${BOOT}; fel" "$T/val.config"
run_mut "bootcmd fel" "$T/val.config"
set_boot "${BOOT}; run bootcmd_mmc0" "$T/val.config"
run_mut "bootcmd run bootcmd_mmc0" "$T/val.config"
set_boot "${BOOT} || run distro_bootcmd" "$T/val.config"
run_mut "bootcmd || run distro_bootcmd" "$T/val.config"
set_boot "${BOOT%?}]" "$T/val.config"
run_mut "bootcmd one-character change" "$T/val.config"

# -include of emmc-env-flags.h is eMMC-only. The SD make must not gain it.
if ! grep -q 'EMMC_KCFLAGS=.*-include /src/image/uboot/emmc-env-flags.h' \
    "$ROOT/image/ubuild-inner.sh"
then
    fail "ubuild-inner.sh eMMC KCFLAGS missing -include emmc-env-flags.h"
fi
if grep -n 'make -C "$src" O="$O" ' "$ROOT/image/ubuild-inner.sh" \
    | grep -v O_EMMC | grep -q emmc-env-flags
then
    fail "SD U-Boot make gained emmc-env-flags.h"
fi

# Flags header mutations. The checker reads emmc-env-flags.h next to itself.
mkdir -p "$T/chk"
cp "$CHECK" "$T/chk/check-emmc-config.sh"
cp "$ROOT/image/uboot/emmc-bootcmd.txt" "$T/chk/emmc-bootcmd.txt"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
chmod 755 "$T/chk/check-emmc-config.sh"
if ! "$T/chk/check-emmc-config.sh" "$T/good.config" \
    >"$T/chk.out" 2>"$T/chk.err"
then
    cat "$T/chk.err" >&2
    fail "copied checker rejected the known-good .config"
fi

run_hdr() {
    _name=$1
    total=$((total + 1))
    set +e
    "$T/chk/check-emmc-config.sh" "$T/good.config" \
        >"$T/mut.out" 2>"$T/mut.err"
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        survived="$survived $_name"
        printf '%s\n' "SURVIVED $_name" >&2
        return 0
    fi
    caught=$((caught + 1))
}

cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "bootcmd:sw,boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list includes bootcmd"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "preboot:sw,boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list includes preboot"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "bootcount:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list missing boot_slot"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "boot_slot:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list missing bootcount"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "boot_slot:sw,bootcount:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list missing upgrade_available"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "boot_slot:sw,bootcount:sw,upgrade_available:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list missing rollback"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "bootlimit:sw,boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list includes bootlimit"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "altbootcmd:sw,boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list includes altbootcmd"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define CFG_ENV_FLAGS_LIST_STATIC "pf_try:sw,boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw"' \
    > "$T/chk/emmc-env-flags.h"
run_hdr "flags list includes pf_try"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
printf '%s\n' '#define SOMETHING_ELSE 1' > "$T/chk/emmc-env-flags.h"
run_hdr "flags header missing CFG_ENV_FLAGS_LIST_STATIC"
rm -f "$T/chk/emmc-env-flags.h"
run_hdr "flags header missing"
ln -s "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"
run_hdr "flags header is a symlink"
rm -f "$T/chk/emmc-env-flags.h"
cp "$ROOT/image/uboot/emmc-env-flags.h" "$T/chk/emmc-env-flags.h"

printf 'emmc config mutations: %s/%s caught\n' "$caught" "$total"
if [ -n "$survived" ]; then
    fail "mutations survived:$survived"
fi
if [ "$caught" -ne "$total" ] || [ "$total" -eq 0 ]; then
    fail "caught $caught of $total"
fi
echo "test_emmc_config_check ok"
