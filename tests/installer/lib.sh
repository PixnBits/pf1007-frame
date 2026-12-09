# shellcheck shell=sh
# Shared installer test helpers. Source after ROOT is set.

PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
installer_build() {
    _mb=${PF_MAKE_ROOT:-$ROOT}
    if [ ! -x "$_mb/out/bin/pf1007-installer" ]; then
        make -C "$_mb" -s out/host/fwtool out/host/streamstat out/host/mkfat16 \
            out/bin/pf1007-installer >/dev/null
    fi
}

installer_setup() {
    T=$(mktemp -d)
    pf_tmp_register "$T"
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
    # Fake SD: 1200 MiB sparse with the same sfdisk script mk-sd-image uses.
    _mb=1048576
    truncate -s $((1200 * _mb)) "$T/sd.img"
    # shellcheck disable=SC1091
    . "$ROOT/image/installer/lib/mbr-layout.env"
    pf_sfdisk_script | sfdisk -q "$T/sd.img"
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
    if [ -z "${PF_DEBUGFS:-}" ]; then
        PF_DEBUGFS=$(command -v debugfs || true)
        export PF_DEBUGFS
    fi
    export PF_UI="$ROOT/out/bin/pf1007-installer"
    export PF_CHECK_FIRMWARE="$ROOT/image/installer/check-firmware.sh"
    export PF_FIRMWARE_MANIFEST="$ROOT/image/firmware.sha256"
    export PF_BUILDINFO="$T/p1/BUILDINFO"
    export PF_INSTALLER_DECISION=notnow
    export PF_EMMC_TARGET=install
    export PF_MMC_WAIT_S=0
    export PF_TRACE_SPOOL="$T/pf-boot.log"
    export PF_WDT_META="$T/wdt-meta"
    unset PF_FAULT PF_TOUCH_FAIL PF_WDT_RESET PF_STEP \
        PF_BACKUP_MP PF_MKFS_LOG PF_BACKUP_SRC_BLOCK PF_TEST_BLOCK_NODES PF_EXTRACT_MODE \
        PF_P3_IMG PF_EXTRACT_IMG PF_EXTRACT_WORK_IMG \
        PF_TRAP_RC PF_TRAP_STEP PF_TRAP_FN PF_FN \
        PF_WDT_CLOCK PF_WDT_HELD PF_WDT_LAST PF_WDT_PID PF_WDT_STOP \
        PF_MIRROR PF_NBWRITE_ANY PF_DMESG PF_FAIL_CONTEXT
    export PF_SD_FREE_BYTES=$((800 * 1024 * 1024))
    printf 'PF_EMMC_TARGET=install\nPF_DEV_CONSOLE=0\n' > "$PF_BUILDINFO"
    : > "$PF_WATCHDOG"
    # Check stays skipped unless a test opts in. Production ignores this file.
    installer_pin_work_fs ext4
}

# Pin the background-check mount table. KIND is ext4 (check skipped) or
# tmpfs (check may run). WORKDIR defaults to $PF_WORK_DIR, then $T/work.
# Honored only when PF_INSTALLER_TEST=1. A space in the path is \040.
installer_pin_work_fs() {
    _pin_kind=$1
    _pin_wd=${2:-}
    if [ -z "$_pin_wd" ]; then
        _pin_wd=${PF_WORK_DIR:-}
    fi
    if [ -z "$_pin_wd" ]; then
        _pin_wd=${T:?}/work
    fi
    case $_pin_kind in
        ext4|tmpfs) ;;
        *)
            printf '%s\n' "installer_pin_work_fs: bad kind $_pin_kind" >&2
            return 1
            ;;
    esac
    if [ "${PF_INSTALLER_TEST:-}" != 1 ]; then
        printf '%s\n' "installer_pin_work_fs: requires PF_INSTALLER_TEST=1" >&2
        return 1
    fi
    if [ -z "${T:-}" ]; then
        printf '%s\n' "installer_pin_work_fs: T is unset" >&2
        return 1
    fi
    _pin_canon=$(cd -P -- "$_pin_wd" && pwd -P) || return 1
    _pin_mf=$T/mounts.pinned
    {
        printf '%s\n' '/dev/root / ext4 rw 0 0'
        if [ "$_pin_kind" = tmpfs ]; then
            _pin_enc=$(printf '%s\n' "$_pin_canon" | sed 's/ /\\040/g')
            printf '%s\n' "tmpfs ${_pin_enc} tmpfs rw 0 0"
        fi
    } > "$_pin_mf"
    PF_MOUNTS_FILE=$_pin_mf
    export PF_MOUNTS_FILE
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
    pf_tmp_register "$_tmp"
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
    if [ -n "${PF_SD_SECTORS:-}" ]; then
        _sd_secs=$PF_SD_SECTORS
    else
        _sd_secs=$(wc -c < "$T/sd.img" | awk '{ print int($1/512) }')
    fi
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
    # Kernel MMC sysfs: cid is hex, serial is 0x%08x (not a decimal integer).
    printf '1501004d4147324743032ae2b418b055\n' \
        > "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/cid"
    printf '0x2ae2b418\n' \
        > "$T/sys/devices/platform/soc/1c11000.mmc/mmc_host/mmc2/mmc2:0001/serial"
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
    # Also drop every path registered with the temp helper. Tests that
    # replace the EXIT trap with this function still remove those paths.
    pf_tmp_cleanup || true
}

# BusyBox 1.37 mke2fs usage, as separate words:
# [-Fn] [-b BLK] [-i RATIO] [-I BYTES] [-m PCT] [-L LABEL] BLOCKDEV [KBYTES]
# Rejects -t and every other flag. Never opens /dev or a block device.
# PF_MKE2FS_STUB_MODE: ok (honor -L), magic, label, rc.
# PF_MKE2FS_STUB_RC is the status in rc mode. PF_MKE2FS_STUB_LOG records argv.
installer_busybox_mke2fs_stub() {
    _stub=$1
    cat > "$_stub" << 'EOF'
#!/bin/sh
set -eu
if [ -n "${PF_MKE2FS_STUB_LOG:-}" ]; then
    printf '%s\n' "$*" >> "$PF_MKE2FS_STUB_LOG"
fi
dev=
kb=
label=
while [ "$#" -gt 0 ]; do
    a=$1
    shift
    case "$a" in
        -F|-n|-Fn|-nF) ;;
        -b|-i|-I|-m)
            if [ "$#" -eq 0 ]; then
                echo "missing argument for $a" >&2
                exit 2
            fi
            shift
            ;;
        -L)
            if [ "$#" -eq 0 ]; then
                echo "missing argument for -L" >&2
                exit 2
            fi
            label=$1
            shift
            ;;
        -*)
            echo "unsupported flag $a" >&2
            exit 2
            ;;
        *)
            if [ -z "$dev" ]; then
                dev=$a
            elif [ -z "$kb" ]; then
                case "$a" in
                    ''|*[!0-9]*)
                        echo "extra argument" >&2
                        exit 2
                        ;;
                esac
                kb=$a
            else
                echo "extra argument" >&2
                exit 2
            fi
            ;;
    esac
done
if [ -z "$dev" ]; then
    echo "missing device" >&2
    exit 2
fi
case "$dev" in
    /dev|/dev/*)
        echo "refusing /dev mkfs" >&2
        exit 1
        ;;
esac
if [ -b "$dev" ]; then
    echo "refusing block mkfs" >&2
    exit 1
fi
mode=${PF_MKE2FS_STUB_MODE:-ok}
case "$mode" in
    rc)
        exit "${PF_MKE2FS_STUB_RC:-1}"
        ;;
    ok|magic|label) ;;
    *)
        echo "bad stub mode" >&2
        exit 2
        ;;
esac
case "$mode" in
    magic) printf '%b' '\004\051' ;;
    *) printf '%b' '\123\357' ;;
esac | dd of="$dev" bs=1 seek=1080 conv=notrunc status=none
dd if=/dev/zero of="$dev" bs=1 seek=1144 count=16 conv=notrunc status=none
case "$mode" in
    label) printf '%s' NOTLABEL ;;
    *) printf '%s' "$label" ;;
esac | dd of="$dev" bs=1 seek=1144 conv=notrunc count=16 status=none
exit 0
EOF
    chmod 755 "$_stub"
}
