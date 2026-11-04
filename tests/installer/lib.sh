# shellcheck shell=sh
# Shared installer test helpers. Source after ROOT is set.

installer_build() {
    _mb=${PF_MAKE_ROOT:-$ROOT}
    if [ ! -x "$_mb/out/bin/pf1007-installer" ]; then
        make -C "$_mb" -s out/host/fwtool out/host/streamstat out/host/mkfat16 \
            out/bin/pf1007-installer >/dev/null
    fi
}

installer_setup() {
    T=$(mktemp -d)
    export T
    mkdir -p "$T/sys/block" "$T/proc/device-tree" "$T/p1/firstboot" "$T/p2/log" \
        "$T/p3" "$T/p4" "$T/work" "$T/firmware"
    printf 'pixnbits,pf1007\0allwinner,sun8i-a33\0' > "$T/proc/device-tree/compatible"
    python3 "$ROOT/tests/fw/make_fixture_emmc.py" "$T/fix" >/dev/null
    cp "$T/fix/emmc-user.img" "$T/emmc.img"
    # eGON.BT0 at 8 KiB + 4
    printf 'xxxxeGON.BT0' | dd of="$T/emmc.img" bs=1 seek=8192 conv=notrunc status=none
    dd if=/dev/zero of="$T/boot0.bin" bs=512 count=8 status=none
    printf 'xxxxeGON.BT0' | dd of="$T/boot0.bin" bs=1 seek=0 conv=notrunc status=none
    dd if=/dev/zero of="$T/boot1.bin" bs=512 count=8 status=none
    printf '00' > "$T/ext_csd.bin"
    # Fake SD: 1200 MiB sparse with release MBR (p1, p2, empty p3, p4)
    _mb=1048576
    truncate -s $((1200 * _mb)) "$T/sd.img"
    # MBR
    dd if=/dev/zero of="$T/sd.img" bs=512 count=1 conv=notrunc status=none
    printf '\161\361\000\120' | dd of="$T/sd.img" bs=1 seek=440 conv=notrunc status=none
    # p1 start 2048 size 131072 type 83 bootable
    installer_write_part "$T/sd.img" 0 2048 131072 131 128
    installer_write_part "$T/sd.img" 1 133120 2097152 131 0
    installer_write_part "$T/sd.img" 3 2230272 65536 14 0
    printf '\125\252' | dd of="$T/sd.img" bs=1 seek=510 conv=notrunc status=none
    mkdir -p "$T/p1/firstboot"
    printf '1\n' > "$T/p1/firstboot/.present"
    export PF_SD_SECTORS=$((1200 * 1024 * 1024 / 512))
    installer_fake_sys
    EMMC_SHA=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
    export EMMC_SHA
    export PF_INSTALLER_TEST=1
    export PF_INSTALLER_ROOT="${PF_INSTALLER_ROOT:-$ROOT/image/installer}"
    export PF_SYSFS="$T/sys"
    export PF_PROC="$T/proc"
    export PF_SD_NODE="$T/sd.img"
    export PF_EMMC_NODE="$T/emmc.img"
    export PF_BOOT0_NODE="$T/boot0.bin"
    export PF_BOOT1_NODE="$T/boot1.bin"
    export PF_EXT_CSD="$T/ext_csd.bin"
    export PF_P1="$T/p1"
    export PF_P2="$T/p2"
    export PF_P3="$T/p3"
    export PF_P4="$T/p4"
    export PF_FIRMWARE_DEST="$T/p1/firmware"
    export PF_REPORT="$T/p4/pf1007-report.txt"
    export PF_LOG="$T/p2/log/firstboot.log"
    export PF_SCREEN="$T/screen.txt"
    export PF_WATCHDOG="$T/watchdog"
    export PF_WORK_DIR="$T/work"
    export PF_SD_SECTORS=$((1200 * 1024 * 1024 / 512))
    export PF_SD_FREE_BYTES=$((800 * 1024 * 1024))
    export PF_FWTOOL="$ROOT/out/host/fwtool"
    export PF_STREAMSTAT="$ROOT/out/host/streamstat"
    export PF_UI="$ROOT/out/bin/pf1007-installer"
    export PF_CHECK_FIRMWARE="$ROOT/image/installer/check-firmware.sh"
    export PF_FIRMWARE_MANIFEST="$ROOT/image/firmware.sha256"
    export PF_BUILDINFO="$T/p1/BUILDINFO"
    export PF_EXTRACT_IMG="$T/emmc.img"
    export PF_INSTALLER_DECISION=notnow
    export PF_EMMC_TARGET=install
    unset PF_FAULT PF_TOUCH_FAIL PF_WDT_RESET PF_STEP
    export PF_SD_FREE_BYTES=$((800 * 1024 * 1024))
    printf 'PF_EMMC_TARGET=install\nPF_DEV_CONSOLE=0\n' > "$PF_BUILDINFO"
    : > "$PF_WATCHDOG"
}

installer_write_part() {
    _img=$1
    _slot=$2
    _start=$3
    _size=$4
    _type=$5
    _boot=$6
    _off=$((446 + _slot * 16))
    _tmp=$(mktemp)
    printf "\\$(printf '%03o' "$_boot")\\000\\000\\000\\$(printf '%03o' "$_type")\\000\\000\\000" > "$_tmp"
    installer_le32 "$_start" >> "$_tmp"
    installer_le32 "$_size" >> "$_tmp"
    dd if="$_tmp" of="$_img" bs=1 seek="$_off" conv=notrunc status=none
    rm -f "$_tmp"
}

installer_le32() {
    _n=$1
    printf "\\$(printf '%03o' $((_n & 255)))\\$(printf '%03o' $(((_n >> 8) & 255)))\\$(printf '%03o' $(((_n >> 16) & 255)))\\$(printf '%03o' $(((_n >> 24) & 255)))"
}

installer_fake_sys() {
    _emmc_secs=$(wc -c < "$T/emmc.img" | awk '{ print int($1/512) }')
    _sd_secs=$PF_SD_SECTORS
    mkdir -p "$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001"
    mkdir -p "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001"
    mkdir -p "$T/sys/block/mmcblk0" "$T/sys/block/mmcblk2"
    mkdir -p "$T/sys/block/mmcblk2boot0" "$T/sys/block/mmcblk2boot1"
    ln -sfn ../../devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001 \
        "$T/sys/block/mmcblk0/device"
    ln -sfn ../../devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001 \
        "$T/sys/block/mmcblk2/device"
    printf 'SD\n' > "$T/sys/devices/platform/soc/1c0f000.mmc/mmc_host/mmc0/mmc0:0001/type"
    printf 'MMC\n' > "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/type"
    printf 'goodman\n' > "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/name"
    printf '%s\n' "$_sd_secs" > "$T/sys/block/mmcblk0/size"
    printf '%s\n' "$_emmc_secs" > "$T/sys/block/mmcblk2/size"
    printf '0\n' > "$T/sys/block/mmcblk0/ro"
    printf '1\n' > "$T/sys/block/mmcblk2/ro"
    printf '1\n' > "$T/sys/block/mmcblk2boot0/ro"
    printf '1\n' > "$T/sys/block/mmcblk2boot1/ro"
}

installer_run() {
    sh "$ROOT/image/installer/pf-firstboot.sh"
}

installer_emmc_unchanged() {
    _got=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
    [ "$_got" = "$EMMC_SHA" ]
}

installer_no_wifi_trace() {
    if [ -f "$PF_LOG" ] && grep -E 'insmod aic8800|wpa_supplicant' "$PF_LOG"; then
        return 1
    fi
    return 0
}

installer_cleanup() {
    if [ -n "${T:-}" ]; then
        rm -rf "$T"
    fi
}
