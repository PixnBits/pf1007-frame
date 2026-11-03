#!/bin/sh
# Development utility. End users never need this: the first-boot installer does it on the frame.
# Read a raw image, a gzip backup plus MANIFEST.txt, or a directory.
# Never writes the source. Refuses block devices, character devices, and /dev paths.
# Wifi files are copied to a temp name in the output directory and renamed.
# A symlinked output directory or silead/ is refused. A destination symlink
# is replaced, not followed.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
FWTOOL=${PF_FWTOOL:-$ROOT/out/host/fwtool}

usage() {
    printf '%s\n' "usage: extract-firmware.sh SRC OUTDIR [--touch-variant NAME]" >&2
    exit 2
}

src=${1:-}
out=${2:-}
variant=
if [ -z "$src" ] || [ -z "$out" ]; then
    usage
fi
shift 2
while [ "$out" != / ] && [ "$out" != "${out%/}" ]; do
    out=${out%/}
done
while [ $# -gt 0 ]; do
    case "$1" in
        --touch-variant)
            if [ $# -lt 2 ] || [ -z "${2:-}" ]; then
                usage
            fi
            variant=$2
            shift 2
            ;;
        *)
            usage
            ;;
    esac
done

# mutation-anchor: extract-dev-path
case "$src" in
    /dev | /dev/*)
        printf '%s\n' "refuse device path" >&2
        exit 1
        ;;
esac
# mutation-anchor: extract-dev-path-end
# mutation-anchor: extract-dev-type
if [ -b "$src" ] || [ -c "$src" ]; then
    printf '%s\n' "refuse device path" >&2
    exit 1
fi
# mutation-anchor: extract-dev-type-end
src_c=$(realpath "$src" 2>/dev/null || true)
out_c=$(realpath -m "$out")
# mutation-anchor: extract-src-out
if [ -n "$src_c" ]; then
    case "$out_c" in
        "$src_c" | "$src_c"/*)
            printf '%s\n' "refuse to write the source" >&2
            exit 1
            ;;
    esac
    case "$src_c" in
        "$out_c" | "$out_c"/*)
            printf '%s\n' "refuse to write the source" >&2
            exit 1
            ;;
    esac
fi
# mutation-anchor: extract-src-out-end

wifi="aic_userconfig_8800dc.txt
fmacfw_calib_8800dc_h_u02.bin
fmacfw_patch_8800dc_h_u02.bin
fmacfw_patch_tbl_8800dc_h_u02.bin
fw_adid_8800dc_u02h.bin
fw_patch_8800dc_u02h.bin
fw_patch_table_8800dc_u02h.bin"

part_label() {
    dumpe2fs -h "$1" 2>/dev/null | awk -F: '
        $1 ~ /^Filesystem volume name$/ {
            gsub(/^[ \t]+|[ \t]+$/, "", $2)
            print $2
            exit
        }
    ' || true
}

each_wifi() {
    printf '%s\n' "$wifi" > "$work/wifi.txt"
    while IFS= read -r _name; do
        [ -n "$_name" ] || continue
        "$@" "$_name"
    done < "$work/wifi.txt"
}

place_file() {
    _pf_tmp=$(mktemp "$out/.fw.XXXXXX")
    cp "$1" "$_pf_tmp"
    # mutation-anchor: extract-place-tmp
    mv -f "$_pf_tmp" "$2"
    # mutation-anchor: extract-place-tmp-end
}

copy_one() {
    if [ -f "$_src_dir/$1" ]; then
        place_file "$_src_dir/$1" "$_dest/$1"
    fi
}

take_variant() {
    _script=$1
    _ko=$2
    if [ -z "$variant" ]; then
        if [ ! -f "$_script" ]; then
            printf '%s\n' "missing script.bin" >&2
            exit 1
        fi
        variant=$("$FWTOOL" scriptbin "$_script" ctp_para ctp_name)
    fi
    if [ -z "$variant" ]; then
        printf '%s\n' "missing touch variant" >&2
        exit 1
    fi
    case "$variant" in
        */*|*..*|"")
            printf '%s\n' "bad touch variant" >&2
            exit 1
            ;;
    esac
    mkdir -p "$out/silead"
    _gsl_tmp=$work/gsl-$variant.fw
    rm -f "$_gsl_tmp"
    "$FWTOOL" gsl "$_ko" "$variant" "$_gsl_tmp"
    mv -f "$_gsl_tmp" "$out/silead/$variant.fw"
    printf 'ctp_name=%s\n' "$variant"
}

from_dir() {
    if [ -d "$src/vendor/modules" ]; then
        moddir=$src/vendor/modules
    else
        moddir=$src
    fi
    if [ -f "$moddir/gslX680new.ko" ]; then
        ko=$moddir/gslX680new.ko
    else
        ko=$src/gslX680new.ko
    fi
    if [ ! -f "$ko" ]; then
        printf '%s\n' "missing gslX680new.ko" >&2
        exit 1
    fi
    mkdir -p "$out"
    _src_dir=$moddir
    _dest=$out
    each_wifi copy_one
    take_variant "$src/script.bin" "$ko"
}

from_image() {
    img=$1
    mbr=$work/mbr.txt
    "$FWTOOL" mbr "$img" > "$mbr"
    sys=
    script=$work/script.bin
    rm -f "$script"
    while IFS= read -r line; do
        set -- $line
        name=$1
        start=$2
        size=$3
        typ=$4
        case "$typ" in
            05|0f|85) continue ;;
        esac
        case "$start" in
            ''|*[!0-9]*) printf '%s\n' "bad partition start" >&2; exit 1 ;;
        esac
        case "$size" in
            ''|*[!0-9]*) printf '%s\n' "bad partition size" >&2; exit 1 ;;
        esac
        if [ "$size" -gt 131072 ]; then
            printf '%s\n' "partition is too large" >&2
            exit 1
        fi
        part=$work/$name.img
        dd if="$img" of="$part" bs=512 skip="$start" count="$size" status=none
        label=$(part_label "$part" || true)
        if [ "$label" = "system" ]; then
            sys=$part
        fi
        if [ ! -f "$script" ]; then
            if "$FWTOOL" fat "$part" script.bin > "$work/script.try" 2>/dev/null; then
                mv "$work/script.try" "$script"
            else
                rm -f "$work/script.try"
            fi
        fi
    done < "$mbr"
    if [ -z "$sys" ]; then
        printf '%s\n' "no ext4 volume named system" >&2
        exit 1
    fi
    if [ -z "$variant" ] && [ ! -f "$script" ]; then
        printf '%s\n' "script.bin not found" >&2
        exit 1
    fi
    mkdir -p "$out"
    _sys=$sys
    run_debugfs() {
        # mutation-anchor: extract-debugfs-c
        debugfs -c -R "$1" "$2"
        # mutation-anchor: extract-debugfs-c-end
    }
    dump_one() {
        _dump=$work/wifi-$1
        rm -f "$_dump"
        if ! run_debugfs "dump /vendor/modules/$1 $_dump" "$_sys" \
            >"$work/debugfs.err" 2>&1; then
            cat "$work/debugfs.err" >&2
            exit 1
        fi
        place_file "$_dump" "$out/$1"
    }
    each_wifi dump_one
    ko=$work/gslX680new.ko
    if ! run_debugfs "dump /vendor/modules/gslX680new.ko $ko" "$sys" \
        >"$work/debugfs.err" 2>&1; then
        cat "$work/debugfs.err" >&2
        exit 1
    fi
    take_variant "$script" "$ko"
}

from_gz() {
    case "$src" in
        */*)
            man_dir=${src%/*}
            base=${src##*/}
            ;;
        *)
            man_dir=.
            base=$src
            ;;
    esac
    man=$man_dir/MANIFEST.txt
    if [ ! -f "$man" ]; then
        printf '%s\n' "missing MANIFEST.txt" >&2
        exit 1
    fi
    got=$(sha256sum "$src" | awk '{ print $1 }')
    if awk -v h="$got" -v b="$base" '
        $1 == h && $2 == b { found = 1 }
        END { exit found ? 0 : 1 }
    ' "$man"; then
        :
    else
        printf '%s\n' "backup manifest mismatch" >&2
        exit 1
    fi
    img=$work/emmc-user.img
    gzip -dc "$src" > "$img"
    from_image "$img"
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# mutation-anchor: extract-outdir-link
if [ -L "$out" ]; then
    printf '%s\n' "refuse symlink $out" >&2
    exit 1
fi
# mutation-anchor: extract-outdir-link-end
# mutation-anchor: extract-silead-link
if [ -L "$out/silead" ]; then
    printf '%s\n' "refuse symlink $out/silead" >&2
    exit 1
fi
# mutation-anchor: extract-silead-link-end

if [ -d "$src" ]; then
    from_dir
elif [ -f "$src" ]; then
    case "$src" in
        *.gz) from_gz ;;
        *) from_image "$src" ;;
    esac
else
    printf '%s\n' "missing source" >&2
    exit 1
fi

"$ROOT/tools/fw/check-firmware.sh" "$out"
