#!/bin/sh
# Host checks for the AIC8800 modules. No Docker.
# Without out/image/modules the module inspection is skipped so make test
# stays docker-free. The firmware-assertion fixture always runs.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/aic-assert.XXXXXX")
pf_tmp_register "$tmp"
mkdir -p "$tmp/out/image/modules" "$tmp/out/image/firmware"
: > "$tmp/out/image/modules/aic8800_bsp.ko"
: > "$tmp/out/image/modules/aic8800_fdrv.ko"
: > "$tmp/out/image/u-boot-sunxi-with-spl.bin"
if ! (trap - EXIT; image_assert_no_firmware "$tmp/out/image" 0) >/dev/null 2>&1; then
    echo "allowed module paths were rejected" >&2
    rm -rf "$tmp"
    exit 1
fi
if ! (trap - EXIT; image_assert_no_firmware "$tmp/out/image/modules" 0) >/dev/null 2>&1; then
    echo "modules directory was rejected" >&2
    rm -rf "$tmp"
    exit 1
fi

list=$tmp/list.txt
printf '%s\n' \
    'file /lib/modules/aic8800_bsp.ko out/image/modules/aic8800_bsp.ko 644 0 0' \
    'file /lib/modules/aic8800_fdrv.ko out/image/modules/aic8800_fdrv.ko 644 0 0' \
    > "$list"
if ! image_cpio_forbidden_lines "$list"; then
    echo "allowed module lines were rejected" >&2
    rm -rf "$tmp"
    exit 1
fi
reject_line() {
    printf '%s\n' "$1" > "$list"
    if image_cpio_forbidden_lines "$list" >/dev/null 2>&1; then
        echo "cpio line was allowed: $1" >&2
        exit 1
    fi
}
reject_line 'file /opt/aic8800_bsp.ko out/image/modules/aic8800_bsp.ko 644 0 0'
reject_line 'file /lib/modules/extra/aic8800_fdrv.ko out/image/modules/aic8800_fdrv.ko 644 0 0'
reject_line 'file /lib/modules/aic8800_bsp.ko out/build/aic8800_bsp.ko 644 0 0'
reject_line 'file /lib/modules/aic8800_fdrv.ko third_party/aic8800/aic8800_fdrv.ko 644 0 0'
reject_line 'file /lib/modules/other.ko out/image/modules/other.ko 644 0 0'

reject_file() {
    mkdir -p "$(dirname "$1")"
    : > "$1"
    if (trap - EXIT; image_assert_no_firmware "$2" 0) >/dev/null 2>&1; then
        echo "firmware file was allowed: $1" >&2
        exit 1
    fi
    rm -rf "$3"
}
fw=$(mktemp -d "${TMPDIR:-/tmp}/aic-fw.XXXXXX")
pf_tmp_register "$fw"
reject_file "$fw/lib/firmware/aic8800/fmacfw.bin" "$fw" "$fw"
blob=$(mktemp -d "${TMPDIR:-/tmp}/aic-blob.XXXXXX")
pf_tmp_register "$blob"
reject_file "$blob/aic8800fw.bin" "$blob" "$blob"
reject_file "$tmp/out/image/radio.fw" "$tmp" "$tmp/out/image/radio.fw"
reject_file "$tmp/out/image/aic_userconfig_8800dc.txt" "$tmp" "$tmp/out/image/aic_userconfig_8800dc.txt"
reject_file "$tmp/out/image/fmacfw_8800dc.bin" "$tmp" "$tmp/out/image/fmacfw_8800dc.bin"
reject_file "$tmp/silead/gsl.fw" "$tmp" "$tmp/silead"
rm -rf "$tmp"
echo "firmware assertion ok"

moddir=$ROOT/out/image/modules
if [ ! -d "$moddir" ] || [ ! -f "$moddir/aic8800_bsp.ko" ] || [ ! -f "$moddir/aic8800_fdrv.ko" ]; then
    echo "skip: no modules built"
    exit 0
fi
rel_file=$ROOT/out/build/linux/include/config/kernel.release
if [ ! -f "$rel_file" ]; then
    echo "missing $rel_file" >&2
    exit 1
fi
rel=$(cat "$rel_file")
for name in aic8800_bsp aic8800_fdrv; do
    ko=$moddir/$name.ko
    lic=$(modinfo -F license "$ko")
    if [ "$lic" != "GPL" ]; then
        echo "$name license $lic" >&2
        exit 1
    fi
    ver=$(modinfo -F vermagic "$ko")
    case "$ver" in
        "$rel"*) ;;
        *)
            echo "$name vermagic $ver want prefix $rel" >&2
            exit 1
            ;;
    esac
    if strings "$ko" | grep -F -e '/data' -e '/sdcard' -e '/src/' -e '/home/'; then
        echo "path string in $name" >&2
        exit 1
    fi
done
if ! modinfo -F parm "$moddir/aic8800_fdrv.ko" | grep -q '^pf_mac:'; then
    echo "fdrv missing parm pf_mac" >&2
    exit 1
fi
echo "check_wifi_modules ok"
