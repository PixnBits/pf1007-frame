#!/bin/sh
# Build a regular-file SD image: MBR label-id 0x50f10071, SPL at 8 KiB,
# p1 1-65 MiB ext2 PFBOOT, p2 65-1089 MiB ext4 PFDATA,
# p4 1089-1121 MiB FAT16 PFREPORT. First boot adds p3.
# Refuses /dev paths and block or character devices. Does not use losetup.
set -eu

# Allowlisted PF_GEN_REL. --check-rel-gen runs only this and does not write.
mksd_refuse_rel_gen() {
    _rg=${PF_GEN_REL:-out/image}
    # mutation-anchor: mk-sd-inner-rel-gen
    case "$_rg" in
        out/image | out/image-devconsole | out/image-devfw | out/image-devconsole-devfw) ;;
        *)
            echo "refuse PF_GEN_REL=$_rg" >&2
            exit 1
            ;;
    esac
    # mutation-anchor: mk-sd-inner-rel-gen-end
}

# Output-tree links for the inner packager. --check-tree-links runs only this.
mksd_refuse_tree_links() {
    # mutation-anchor: tree-links-mksd-inner
    if ! pf_assert_tree_no_links "$1"; then
        exit 1
    fi
    # mutation-anchor: tree-links-mksd-inner-end
}

if [ "${1:-}" = "--check-rel-gen" ]; then
    mksd_refuse_rel_gen
    exit 0
fi

if [ "${1:-}" = "--check-tree-links" ]; then
    # shellcheck disable=SC1091
    . "$(CDPATH= cd -- "$(dirname "$0")" && pwd)/gates.sh"
    mksd_refuse_tree_links "${2:?}"
    exit 0
fi

if [ "${1:-}" = "--inner" ]; then
    shift
    mksd_refuse_rel_gen
    # shellcheck disable=SC1091
    . "$(CDPATH= cd -- "$(dirname "$0")" && pwd)/gates.sh"
    rel_gen=${PF_GEN_REL:-out/image}
    mksd_refuse_tree_links "${PF_INNER_SRC:-/src}/$rel_gen"
    _mksd_dir=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
    # shellcheck disable=SC1091
    . "$_mksd_dir/installer/lib/mbr-layout.env"
    cd /src
    rel=${1:?}
    case "$rel" in
        /dev/* | ../* | */../*) echo "refuse $rel" >&2; exit 1 ;;
        out/*) ;;
        *) echo "target must be under out/" >&2; exit 1 ;;
    esac
    img=/src/$rel
    if [ -L "$img" ] || [ -b "$img" ] || [ -c "$img" ]; then
        echo "refuse special file $img" >&2
        exit 1
    fi
    if [ -e "$img" ] && [ ! -f "$img" ]; then
        echo "refuse non-regular $img" >&2
        exit 1
    fi
    ub=/src/out/image/u-boot-sunxi-with-spl.bin
    [ -f "$ub" ]
    [ -d "/src/$rel_gen/p1" ]
    [ -d "/src/$rel_gen/sd-p2" ]
    work=/src/$rel_gen/sd-work
    rm -rf "$work"
    mkdir -p "$work"
    # Filesystem UUID and directory hash seed are fixed so two clean
    # image-sd builds match byte for byte. Inode times follow
    # SOURCE_DATE_EPOCH (E2FSPROGS_FAKE_TIME), not the wall clock.
    # p1 PFBOOT UUID 50f10071-0000-4000-8000-000000000001
    #    hash_seed  50f10071-0000-4000-8000-000000000011
    # p2 PFDATA UUID 50f10071-0000-4000-8000-000000000002
    #    hash_seed  50f10071-0000-4000-8000-000000000012
    # lazy_itable_init=0 and lazy_journal_init=0 keep uninitialized tables from holding stale bytes.
    # mke2fs -d walks the source with readdir(); stage a copy in LC_ALL=C
    # path order so inode assignment does not depend on host dentry order.
    pf_stage_sorted() {
        _src=$1
        _dst=$2
        _st_epoch=${3:-0}
        rm -rf "$_dst"
        mkdir -p "$_dst"
        # files and dirs, parents before children via path sort
        (cd "$_src" && find . -mindepth 1 | sed 's|^\.\/||' ) | LC_ALL=C sort | while IFS= read -r _rel; do
            if [ -d "$_src/$_rel" ]; then
                mkdir -p "$_dst/$_rel"
            elif [ -f "$_src/$_rel" ] || [ -L "$_src/$_rel" ]; then
                mkdir -p "$_dst/$(dirname "$_rel")"
                cp -a "$_src/$_rel" "$_dst/$_rel"
            fi
        done
        # Pin atime/mtime so mke2fs -d does not copy the host wall clock.
        # Do not chown: image_docker runs as the host uid and cannot
        # chown 0:0. uid/gid are rewritten in pf_pin_fs_times via debugfs.
        find "$_dst" -exec touch -h -d "@$_st_epoch" {} +
    }
    # After mke2fs -d, ctime (and ext4 crtime) still follow the host clock.
    # debugfs rewrites those fields and the inode checksums.
    pf_pin_fs_times() {
        _img=$1
        _src=$2
        _epoch=$3
        _cmds=$work/debugfs.cmds
        {
            for _path in / /lost+found; do
                printf 'sif %s uid 0\nsif %s gid 0\n' "$_path" "$_path"
                printf 'sif %s atime %s\nsif %s mtime %s\nsif %s ctime %s\n' \
                    "$_path" "$_epoch" "$_path" "$_epoch" "$_path" "$_epoch"
            done
            (cd "$_src" && find . -mindepth 1 | sed 's|^\.|/|' | sed 's|^//|/|' | LC_ALL=C sort) | while IFS= read -r _path; do
                [ -n "$_path" ] || continue
                printf 'sif %s uid 0\nsif %s gid 0\n' "$_path" "$_path"
                printf 'sif %s atime %s\nsif %s mtime %s\nsif %s ctime %s\n' \
                    "$_path" "$_epoch" "$_path" "$_epoch" "$_path" "$_epoch"
            done
        } > "$_cmds"
        if ! debugfs -w -f "$_cmds" "$_img" >/dev/null; then
            echo "debugfs inode pin failed on $_img" >&2
            exit 1
        fi
    }
    _epoch=${SOURCE_DATE_EPOCH:-0}
    case "$_epoch" in
        ''|*[!0-9]*) _epoch=0 ;;
    esac
    pf_stage_sorted "/src/$rel_gen/p1" "$work/p1-src" "$_epoch"
    pf_stage_sorted "/src/$rel_gen/sd-p2" "$work/p2-src" "$_epoch"
    E2FSPROGS_FAKE_TIME=$_epoch mke2fs -q -t ext2 -b 4096 -L PFBOOT \
        -U 50f10071-0000-4000-8000-000000000001 \
        -E hash_seed=50f10071-0000-4000-8000-000000000011,root_owner=0:0,lazy_itable_init=0,lazy_journal_init=0 \
        -d "$work/p1-src" "$work/p1.img" 64M
    pf_pin_fs_times "$work/p1.img" "$work/p1-src" "$_epoch"
    E2FSPROGS_FAKE_TIME=$_epoch mke2fs -q -t ext4 -b 4096 -L PFDATA \
        -U 50f10071-0000-4000-8000-000000000002 \
        -E hash_seed=50f10071-0000-4000-8000-000000000012,root_owner=0:0,lazy_itable_init=0,lazy_journal_init=0 \
        -O ^orphan_file,^metadata_csum_seed \
        -d "$work/p2-src" "$work/p2.img" 1024M
    pf_pin_fs_times "$work/p2.img" "$work/p2-src" "$_epoch"
    [ -f "/src/$rel_gen/p4.fat" ]
    MB=1048576
    rm -f "$img"
    truncate -s $((1121 * MB)) "$img"
    pf_sfdisk_script | sfdisk -q "$img"
    dd if="$ub" of="$img" bs=1024 seek=8 conv=notrunc status=none
    dd if="$work/p1.img" of="$img" bs="$MB" seek=1 conv=notrunc,sparse status=none
    dd if="$work/p2.img" of="$img" bs="$MB" seek=65 conv=notrunc,sparse status=none
    dd if="/src/$rel_gen/p4.fat" of="$img" bs="$MB" seek=1089 conv=notrunc,sparse status=none
    ubs=$(stat -c%s "$ub")
    if [ $((8192 + ubs)) -ge "$MB" ]; then
        echo "SPL reaches partition 1" >&2
        exit 1
    fi
    dd if="$img" bs=1024 skip=8 count=$(((ubs + 1023) / 1024)) status=none | head -c "$ubs" > "$work/spl.got"
    cmp "$work/spl.got" "$ub"
    dd if="$img" bs="$MB" skip=1 count=64 status=none > "$work/p1.got"
    cmp "$work/p1.got" "$work/p1.img"
    dd if="$img" bs="$MB" skip=65 count=1024 status=none > "$work/p2.got"
    cmp "$work/p2.got" "$work/p2.img"
    dd if="$img" bs="$MB" skip=1089 count=32 status=none > "$work/p4.got"
    cmp "$work/p4.got" "/src/$rel_gen/p4.fat"
    sfdisk -d "$img"
    rm -rf "$work"
    echo "sd image $img"
    exit 0
fi

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
default_img=$PF_GEN_OUT/pf1007-sd.img
target=${1:-$default_img}
target=$(pf_strip_slashes "$target")
case "$target" in
    /*) ;;
    *) target=$ROOT/$target ;;
esac
# mutation-anchor: mksd-target-raw
if [ -L "$target" ] || [ -b "$target" ] || [ -c "$target" ]; then
    echo "refuse special file $target" >&2
    exit 1
fi
if [ -e "$target" ] && [ ! -f "$target" ]; then
    echo "refuse non-regular $target" >&2
    exit 1
fi
# mutation-anchor: mksd-target-raw-end
target=$(pf_canon "$target")
case "$target" in
    "$ROOT"/*)
        _tr=${target#"$ROOT"/}
        target=$ROOT/$_tr
        ;;
esac
# mutation-anchor: mk-sd-devconsole-image
if [ "$PF_DEV_CONSOLE" = 1 ] && [ "$target" = "$ROOT/out/image/pf1007-sd.img" ]; then
    echo "dev console image must not be written to out/image/pf1007-sd.img" >&2
    exit 1
fi
# mutation-anchor: mk-sd-devconsole-image-end
# mutation-anchor: mk-sd-release-devconsole
if [ "$PF_DEV_CONSOLE" != 1 ] && [ "$target" = "$ROOT/out/image-devconsole/pf1007-sd.img" ]; then
    echo "release image must not be written to out/image-devconsole/pf1007-sd.img" >&2
    exit 1
fi
# mutation-anchor: mk-sd-release-devconsole-end
# mutation-anchor: mk-sd-devfw-image
if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ "$target" = "$ROOT/out/image/pf1007-sd.img" ]; then
    echo "dev firmware image must not be written to out/image/pf1007-sd.img" >&2
    exit 1
fi
# mutation-anchor: mk-sd-devfw-image-end
# mutation-anchor: mk-sd-release-devfw
if [ -z "${PF_FIRMWARE_DIR:-}" ] && [ "$target" = "$ROOT/out/image-devfw/pf1007-sd.img" ]; then
    echo "release image must not be written to out/image-devfw/pf1007-sd.img" >&2
    exit 1
fi
# mutation-anchor: mk-sd-release-devfw-end
# mutation-anchor: mk-sd-release-devconsole-devfw
if [ -z "${PF_FIRMWARE_DIR:-}" ] && [ "$target" = "$ROOT/out/image-devconsole-devfw/pf1007-sd.img" ]; then
    echo "release image must not be written to out/image-devconsole-devfw/pf1007-sd.img" >&2
    exit 1
fi
# mutation-anchor: mk-sd-release-devconsole-devfw-end
case "$target" in
    /dev/* | */dev/*)
        echo "refuse device path $target" >&2
        exit 1
        ;;
esac
# Dev firmware images stay in the dev output directory. Any name under a
# release output is refused, and so is a subdirectory of the dev output.
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    _sd_parent=$(pf_canon "$(dirname "$target")")
    _sd_image=$(pf_canon "$ROOT/out/image")
    _sd_console=$(pf_canon "$ROOT/out/image-devconsole")
    _sd_gen=$(pf_canon "$PF_GEN_OUT")
    if ! pf_refuse_dev_sd_prefix "$target" "$_sd_image" "$_sd_console"; then
        exit 1
    fi
    if ! pf_refuse_dev_sd_dir "$_sd_parent" "$_sd_gen"; then
        exit 1
    fi
fi
# mutation-anchor: tree-links-mksd-outer
if ! pf_assert_tree_no_links "$PF_GEN_OUT"; then
    exit 1
fi
# mutation-anchor: tree-links-mksd-outer-end
# Release gates and p1/firmware refusal run before any docker call.
if [ -z "${PF_FIRMWARE_DIR:-}" ]; then
    # mutation-anchor: mk-sd-release-gates
    if ! image_assert_no_firmware "$PF_GEN_OUT" 0; then
        exit 1
    fi
    if [ -f "$PF_GEN_OUT/initramfs/list.txt" ]; then
        if ! image_assert_no_firmware_list "$PF_GEN_OUT/initramfs/list.txt"; then
            exit 1
        fi
    fi
    if ! image_assert_release_manifest "$PF_GEN_OUT"; then
        exit 1
    fi
    if ! image_assert_release_uinitrd "$PF_GEN_OUT/p1/uInitrd"; then
        exit 1
    fi
    if [ -f "$PF_GEN_OUT/p1/BUILDINFO" ]; then
        if grep -q '^PF_FIRMWARE=' "$PF_GEN_OUT/p1/BUILDINFO" \
            || grep -q '^PF_NO_FIRMWARE=0$' "$PF_GEN_OUT/p1/BUILDINFO"; then
            echo "release image BUILDINFO names firmware" >&2
            exit 1
        fi
    fi
    # mutation-anchor: mk-sd-release-gates-end
fi
# mutation-anchor: mk-sd-p1-firmware
_ok_fw_tree=0
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    case "$PF_GEN_OUT" in
        "$ROOT/out/image-devfw" | "$ROOT/out/image-devconsole-devfw") _ok_fw_tree=1 ;;
    esac
fi
if [ -e "$PF_GEN_OUT/p1/firmware" ] && [ "$_ok_fw_tree" != 1 ]; then
    echo "refuse to package p1/firmware" >&2
    exit 1
fi
# mutation-anchor: mk-sd-p1-firmware-end
parent=$(dirname "$target")
mkdir -p "$parent"
real=$(realpath "$parent")
outreal=$(realpath "$ROOT/out")
case "$real/" in
    "$outreal"/*) ;;
    *)
        echo "refuse $target outside out/" >&2
        exit 1
        ;;
esac
if [ -e "$target" ]; then
    rt=$(realpath "$target")
    case "$rt" in
        /dev/*)
            echo "refuse $rt" >&2
            exit 1
            ;;
    esac
fi
case "$target" in
    "$ROOT"/*) rel=${target#"$ROOT"/} ;;
    *)
        echo "target must be an absolute path under the repo out/" >&2
        exit 1
        ;;
esac
if [ ! -f "$PF_GEN_OUT/p1/boot.scr" ] || [ ! -f "$ROOT/out/image/u-boot-sunxi-with-spl.bin" ]; then
    echo "run make image-boot first" >&2
    exit 1
fi
p2=$PF_GEN_OUT/sd-p2
rm -rf "$p2"
mkdir -p "$p2/config" "$p2/photos" "$p2/log"
printf 'setup_done=1\n' > "$p2/config/prefs.txt"
printf '/data/photos\n' > "$p2/config/photo_dir"
if [ ! -x "$ROOT/out/host/mkfat16" ]; then
    mkdir -p "$ROOT/out/host"
    cc -std=c11 -Wall -Wextra -Werror -O2 -o "$ROOT/out/host/mkfat16" \
        "$ROOT/tools/fw/mkfat16.c"
fi
"$ROOT/out/host/mkfat16" format "$PF_GEN_OUT/p4.fat" $((32 * 1048576))
note=$PF_GEN_OUT/p4-note.txt
printf 'PF1007 report will appear here after first boot.\n' > "$note"
"$ROOT/out/host/mkfat16" put "$PF_GEN_OUT/p4.fat" "$note" README.TXT
image_docker sh image/mk-sd-image.sh --inner "$rel"
echo "image-sd ok"
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    image_dev_console_banner
fi
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    image_firmware_banner
fi
