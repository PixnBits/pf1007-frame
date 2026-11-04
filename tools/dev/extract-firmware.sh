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
    printf '%s\n' "Image mode (a raw image or a .gz backup) refuses a firmware hash that is not in the manifest." >&2
    printf '%s\n' "Set PF_ALLOW_UNKNOWN_FIRMWARE=1 to keep that warning and continue. Directory mode only warns." >&2
    printf '%s\n' "A regular file larger than 4 MiB is refused. Other inode types are refused." >&2
    exit 2
}

debugfs_quote() {
    _dq=$1
    _do=
    while [ -n "$_dq" ]; do
        _dc=${_dq%"${_dq#?}"}
        _dq=${_dq#?}
        case "$_dc" in
            '\'|'"') _do=${_do}\\$_dc ;;
            *) _do=${_do}$_dc ;;
        esac
    done
    printf '"%s"' "$_do"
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

hard_read_err() {
    if grep -E 'past end of image|ext4 exceeds partition|outside partition' "$1" >/dev/null; then
        cat "$1" >&2
        exit 1
    fi
}

from_image() {
    image_mode=1
    img=$1
    mbr=$work/mbr.txt
    "$FWTOOL" mbr "$img" > "$mbr"
    sys_start=
    sys_size=
    script=$work/script.bin
    rm -f "$script"
    while IFS= read -r line; do
        set -- $line
        start=$2
        size=$3
        typ=$4
        case "${5:-}" in
            clamped) printf '%s\n' "clamped" ;;
        esac
        case "$typ" in
            05|0f|85) continue ;;
        esac
        case "$start" in
            ''|*[!0-9]*) printf '%s\n' "bad partition start" >&2; exit 1 ;;
        esac
        case "$size" in
            ''|*[!0-9]*) printf '%s\n' "bad partition size" >&2; exit 1 ;;
        esac
        ext4_rc=0
        label=$("$FWTOOL" ext4 "$img" "$start" "$size" 2>"$work/ext4.err") || ext4_rc=$?
        if [ "$ext4_rc" -ne 0 ]; then
            hard_read_err "$work/ext4.err"
        else
            use_part=1
            # mutation-anchor: extract-ext4-label
            if [ "$label" != system ]; then
                use_part=0
            fi
            # mutation-anchor: extract-ext4-label-end
            if [ "$use_part" = 1 ] && [ -z "$sys_start" ]; then
                sys_start=$start
                sys_size=$size
            fi
        fi
        if [ ! -f "$script" ]; then
            fat_rc=0
            "$FWTOOL" fat "$img" script.bin "$start" "$size" >"$work/script.try" 2>"$work/fat.err" || fat_rc=$?
            if grep -q 'oversized BPB' "$work/fat.err"; then
                printf '%s\n' "oversized BPB" >&2
            fi
            if [ "$fat_rc" -eq 0 ]; then
                mv "$work/script.try" "$script"
            else
                hard_read_err "$work/fat.err"
                rm -f "$work/script.try"
            fi
        fi
    done < "$mbr"
    if [ -z "$sys_start" ]; then
        printf '%s\n' "no ext4 volume named system" >&2
        exit 1
    fi
    if [ -z "$variant" ] && [ ! -f "$script" ]; then
        boot_rc=0
        "$FWTOOL" bootpkg "$img" >"$script" 2>"$work/boot.err" || boot_rc=$?
        if [ "$boot_rc" -ne 0 ]; then
            cat "$work/boot.err" >&2
            rm -f "$script"
            exit 1
        fi
        cat "$work/boot.err" >&2
    fi
    if [ -z "$variant" ] && [ ! -f "$script" ]; then
        printf '%s\n' "script.bin not found" >&2
        exit 1
    fi
    require_one() {
        if ! "$FWTOOL" ext4map "$img" "$sys_start" "$sys_size" "/vendor/modules/$1" \
            >"$work/map.out" 2>"$work/map.err"; then
            cat "$work/map.err" >&2
            exit 1
        fi
    }
    each_wifi require_one
    if ! "$FWTOOL" ext4map "$img" "$sys_start" "$sys_size" \
        "/vendor/modules/gslX680new.ko" >"$work/map.out" 2>"$work/map.err"; then
        cat "$work/map.err" >&2
        exit 1
    fi
    mkdir -p "$out"
    sys_off=$(awk -v s="$sys_start" 'BEGIN { printf "%.0f\n", s * 512 }')
    _sys_dev=$img
    # mutation-anchor: extract-debugfs-offset
    _sys_dev="$img?offset=$sys_off"
    # mutation-anchor: extract-debugfs-offset-end
    run_debugfs() {
        # mutation-anchor: extract-debugfs-c
        debugfs -c -R "$1" "$2"
        # mutation-anchor: extract-debugfs-c-end
    }
    dump_request() {
        _qpath=$2
        # mutation-anchor: extract-debugfs-quote
        _qpath=$(debugfs_quote "$2")
        # mutation-anchor: extract-debugfs-quote-end
        run_debugfs "dump $1 $_qpath" "$_sys_dev"
    }
    dump_one() {
        _dump=$work/wifi-$1
        rm -f "$_dump"
        if ! dump_request "/vendor/modules/$1" "$_dump" \
            >"$work/debugfs.err" 2>&1; then
            cat "$work/debugfs.err" >&2
            exit 1
        fi
        place_file "$_dump" "$out/$1"
    }
    each_wifi dump_one
    ko=$work/gslX680new.ko
    if ! dump_request "/vendor/modules/gslX680new.ko" "$ko" \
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
image_mode=0
trap 'rm -rf "$work"' EXIT

remove_one() {
    rm -f "$out/$1"
}

remove_outputs() {
    each_wifi remove_one
    rm -rf "$out/silead"
    rmdir "$out" 2>/dev/null || true
}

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

if [ "$image_mode" = 1 ]; then
    ck=0
    "$ROOT/tools/fw/check-firmware.sh" "$out" >"$work/fw-check.out" || ck=$?
    cat "$work/fw-check.out"
    if [ "$ck" -ne 0 ]; then
        remove_outputs
        exit 1
    fi
    # mutation-anchor: extract-unknown-hash
    if grep -q 'unknown firmware hash' "$work/fw-check.out"; then
        _allow=0
        # mutation-anchor: extract-allow-unknown
        if [ "${PF_ALLOW_UNKNOWN_FIRMWARE:-}" = 1 ]; then
            _allow=1
        fi
        # mutation-anchor: extract-allow-unknown-end
        if [ "$_allow" != 1 ]; then
            remove_outputs
            printf '%s\n' "unknown firmware hash" >&2
            exit 1
        fi
    fi
    # mutation-anchor: extract-unknown-hash-end
else
    "$ROOT/tools/fw/check-firmware.sh" "$out"
fi
