#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

expect_err() {
    _code=$1
    shift
    installer_cleanup 2>/dev/null || true
    installer_setup
    eval "$@"
    EMMC_SHA=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
    export EMMC_SHA
    set +e
    installer_run >"$T/out" 2>"$T/err"
    set -e
    if [ ! -f "$T/screen.txt" ]; then
        echo "$_code missing screen" >&2
        cat "$T/err" >&2
        exit 1
    fi
    if ! grep -q "$_code" "$T/screen.txt"; then
        echo "$_code not on screen" >&2
        cat "$T/screen.txt" >&2
        cat "$T/err" >&2
        exit 1
    fi
    if [ ! -f "$PF_REPORT" ]; then
        echo "$_code missing report" >&2
        exit 1
    fi
    if grep -E '([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}|psk=' "$PF_REPORT"; then
        echo "$_code report not sanitized" >&2
        exit 1
    fi
    installer_emmc_unchanged
    installer_no_wifi_trace
}

expect_err E-01 'rm -rf "$T/sys/block/mmcblk2"'
expect_err E-02 'dd if=/dev/zero of="$T/emmc.img" bs=512 count=1 conv=notrunc status=none; dd if=/dev/zero of="$T/boot0.bin" bs=512 count=1 conv=notrunc status=none'
expect_err E-03 'export PF_SD_FREE_BYTES=1024'
expect_err E-04 'printf "\000\000\000\000" | dd of="$T/sd.img" bs=1 seek=440 conv=notrunc status=none'
expect_err E-05 'export PF_FAULT=pass1:ioerr'
expect_err E-06 'export PF_FAULT=pass2:corrupt'
expect_err E-07 'export PF_FAULT=pass2:full'
expect_err E-10 'printf 0 > "$T/sys/block/mmcblk2/ro"'

plant_nosys() {
    dd if=/dev/zero of="$T/emmc.img" bs=1M count=2 status=none
    printf 'xxxxeGON.BT0' | dd of="$T/emmc.img" bs=1 seek=8192 conv=notrunc status=none
    printf '\125\252' | dd of="$T/emmc.img" bs=1 seek=510 conv=notrunc status=none
}
plant_nowifi() {
    d=$T/nowifi-tree
    mkdir -p "$d/vendor/modules"
    printf x > "$d/vendor/modules/note"
    mke2fs -q -F -t ext4 -O ^has_journal -L system -d "$d" "$T/sys.ext4" 1M >/dev/null
    python3 -c '
import struct, sys
img, ext = sys.argv[1], sys.argv[2]
data = open(ext, "rb").read()
disk = bytearray(max(len(data) + 2048, 4096 * 512))
ent = bytearray(512)
ent[450] = 0x83
struct.pack_into("<II", ent, 454, 8, len(data)//512 + 1)
ent[510], ent[511] = 0x55, 0xAA
disk[0:512] = ent
disk[8*512:8*512+len(data)] = data
open(img, "wb").write(disk)
' "$T/emmc.img" "$T/sys.ext4"
}
plant_e11() {
    "$ROOT/out/host/fwtool" mbr "$T/emmc.img" > "$T/mbr.txt"
    while IFS= read -r _line; do
        [ -n "$_line" ] || continue
        set -- $_line
        _start=$2
        _size=$3
        _typ=$4
        case "$_typ" in
            04|06|0b|0c|0e)
                dd if=/dev/zero of="$T/emmc.img" bs=512 seek="$_start" count="$_size" \
                    conv=notrunc status=none
                ;;
        esac
    done < "$T/mbr.txt"
}
plant_e12() {
    "$ROOT/out/host/fwtool" mbr "$T/emmc.img" > "$T/mbr.txt"
    while IFS= read -r _line; do
        [ -n "$_line" ] || continue
        set -- $_line
        _start=$2
        _size=$3
        _typ=$4
        case "$_typ" in
            05|0f|85) continue ;;
        esac
        [ "$_size" = 0 ] && continue
        _label=$("$ROOT/out/host/fwtool" ext4 "$T/emmc.img" "$_start" "$_size" 2>/dev/null) || _label=
        if [ "$_label" = system ]; then
            _off=$(awk -v s="$_start" 'BEGIN { printf "%.0f\n", s * 512 }')
            debugfs -w -R 'rm /vendor/modules/gslX680new.ko' \
                "$T/emmc.img?offset=$_off" >/dev/null 2>&1 || true
            return 0
        fi
    done < "$T/mbr.txt"
}
expect_err E-08 plant_nosys
expect_err E-09 plant_nowifi
expect_err E-11 plant_e11
expect_err E-12 plant_e12

expect_err E-13 '
  sh "$ROOT/image/installer/pf-firstboot.sh" >/dev/null 2>&1 || true
  printf bad > "$T/p1/firstboot/backup.done"
  printf 1 > "$T/p1/firstboot/verify.fail"
'
# E-14 is not detected on this SoC. An environment flag must not become a screen.
if grep -q 'PF_WDT_RESET' "$ROOT/image/installer/pf-firstboot.sh" \
    "$ROOT/image/installer/lib/"*.sh; then
    echo "PF_WDT_RESET still present in installer" >&2
    exit 1
fi
installer_cleanup
installer_setup
export PF_WDT_RESET=1
set +e
installer_run >"$T/out" 2>"$T/err"
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    echo "PF_WDT_RESET changed the exit code to $rc" >&2
    cat "$T/err" >&2
    exit 1
fi
if [ -f "$T/screen.txt" ] && grep -q 'E-14' "$T/screen.txt"; then
    echo "PF_WDT_RESET produced E-14" >&2
    exit 1
fi
expect_err E-31 '
  export PF_TOUCH_FAIL=1
  printf 1 > "$T/p1/firstboot/touch.reboot"
  gzip -1 -c "$T/emmc.img" > "$T/p3/emmc-user.img.gz"
  h=$(sha256sum "$T/p3/emmc-user.img.gz" | awk "{print \$1}")
  s=$(wc -c < "$T/p3/emmc-user.img.gz" | tr -d " ")
  printf "%s  %s  emmc-user.img.gz\n" "$h" "$s" > "$T/p3/MANIFEST.txt"
  sha=$(sha256sum "$T/p3/MANIFEST.txt" | awk "{print \$1}")
  printf "%s\n" "$sha" > "$T/p1/firstboot/backup.done"
  : > "$T/p1/firstboot/firmware.done"
'

# Real-mode compatible check: missing pixnbits,pf1007 is refused.
installer_cleanup
installer_setup
mkdir -p "$T/proc-real/device-tree"
printf 'allwinner,sun8i-a33\n' > "$T/proc-real/device-tree/compatible"
set +e
env -u PF_INSTALLER_TEST PF_PROC="$T/proc-real" \
    sh -c '
        set -eu
        PF_LIB=$1
        # shellcheck disable=SC1091
        . "$PF_LIB/common.sh"
        # shellcheck disable=SC1091
        . "$PF_LIB/identify.sh"
        pf_require_real_host
    ' sh "$ROOT/image/installer/lib"
rc=$?
set -e
if [ "$rc" -eq 0 ]; then
    echo "real host allowed without pixnbits,pf1007" >&2
    exit 1
fi

echo "test_errors ok"
installer_cleanup
