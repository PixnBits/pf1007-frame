#!/bin/sh
# Host checks for the AIC8800 modules. No Docker.
# Without out/image/modules the module inspection is skipped so make test
# stays docker-free. The firmware-assertion fixture always runs.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/aic-assert.XXXXXX")
mkdir -p "$tmp/out/image/modules" "$tmp/out/image/firmware" "$tmp/elsewhere" "$tmp/silead"
: > "$tmp/out/image/modules/aic8800_bsp.ko"
: > "$tmp/out/image/modules/aic8800_fdrv.ko"
: > "$tmp/out/image/u-boot-sunxi-with-spl.bin"
if ! (trap - EXIT; ROOT=$tmp; image_assert_no_firmware "$tmp/out/image") >/dev/null 2>&1; then
    echo "allowed module paths were rejected" >&2
    rm -rf "$tmp"
    exit 1
fi
: > "$tmp/elsewhere/aic8800_bsp.ko"
if (trap - EXIT; ROOT=$tmp; image_assert_no_firmware "$tmp/elsewhere") >/dev/null 2>&1; then
    echo "module outside out/image/modules was allowed" >&2
    rm -rf "$tmp"
    exit 1
fi
rm -f "$tmp/elsewhere/aic8800_bsp.ko"
plant() {
    : > "$1"
    if (trap - EXIT; ROOT=$tmp; image_assert_no_firmware "$tmp") >/dev/null 2>&1; then
        echo "firmware file was allowed: $1" >&2
        exit 1
    fi
    rm -f "$1"
}
plant "$tmp/out/image/radio.fw"
plant "$tmp/out/image/aic_userconfig_8800dc.txt"
plant "$tmp/out/image/fmacfw_8800dc.bin"
plant "$tmp/out/image/firmware/extra.bin"
plant "$tmp/out/image/note8800.txt"
plant "$tmp/silead/gsl.fw"
plant "$tmp/out/image/aic8800_bsp.ko"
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
