#!/bin/sh
# Arming from the packed initramfs and, when an image dir is given, from
# that image's p1. No source-tree fallback and no python on the runtime path.
# Usage: tests/check_image_arming.sh [image-dir]
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

fail() {
    printf '%s\n' "check_image_arming: $*" >&2
    exit 1
}

PIN=5ec2cdd96ca54378f55a161a6a59626de926ee8dcec18c565162c4b8490a3f6b
IMAGE=${1:-}

T=$(mktemp -d "${TMPDIR:-/tmp}/check-image-arming.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

bb_path() {
    _cfg=$1
    _dest=$2
    _bb=$(command -v busybox) || fail "busybox missing"
    mkdir -p "$_dest"
    cp "$_bb" "$_dest/busybox"
    chmod 755 "$_dest/busybox"
    "$_bb" --list | while IFS= read -r _ap; do
        [ -n "$_ap" ] || continue
        case $_ap in
            busybox) continue ;;
            sh) _key=CONFIG_SH_IS_ASH ;;
            \[) _key=CONFIG_TEST ;;
            *) _key=CONFIG_$(printf '%s' "$_ap" | tr 'a-z-' 'A-Z_') ;;
        esac
        if grep -F -x -q "${_key}=y" "$_cfg"; then
            ln -s busybox "$_dest/$_ap"
        elif [ "$_ap" = sh ] && grep -F -x -q 'CONFIG_SH_IS_HUSH=y' "$_cfg"; then
            ln -s busybox "$_dest/$_ap"
        fi
    done
}

# Fill _stage from list.txt.in. The record is added the way gen.sh adds it.
pack_stage() {
    _srcroot=$1
    _stage=$2
    _list=$_srcroot/image/initramfs/list.txt.in
    [ -f "$_list" ] || fail "missing $_list"
    if ! grep -F -x -q \
        'file /usr/lib/pf1007/installer/lib/sd-fw_env.config image/installer/lib/sd-fw_env.config 644 0 0' \
        "$_list"; then
        fail "config not packed"
    fi
    while read -r _kind _path _file _mode _uid _gid; do
        [ "${_kind:-}" = file ] || continue
        [ -n "${_path:-}" ] || continue
        [ -n "${_file:-}" ] || continue
        _rel=${_path#/}
        _from=
        case $_file in
            @IMAGE@/boot0.sha256)
                _from=$_srcroot/image/uboot/boot0.sha256
                ;;
            @*|/*) continue ;;
            *) _from=$_srcroot/$_file ;;
        esac
        if [ -n "$_from" ] && [ -f "$_from" ] && [ ! -L "$_from" ]; then
            mkdir -p "$_stage/$(dirname "$_rel")"
            cp "$_from" "$_stage/$_rel"
        fi
    done < "$_list"
    _rec=$_srcroot/image/installer/lib/sd-env.verified
    if [ -f "$_rec" ] && [ ! -L "$_rec" ]; then
        mkdir -p "$_stage/usr/lib/pf1007"
        cp "$_rec" "$_stage/usr/lib/pf1007/sd-env.verified"
    fi
    mkdir -p "$_stage/etc"
    printf 'PF_NO_FIRMWARE=1\nPF_DEV_CONSOLE=0\nPF_EMMC_BOOT0=uboot\nPF_VERSION=1.0.0\n' \
        > "$_stage/etc/pf1007-build"
}

# A python command, not the LVGL object name lv_mem_core_micropython.
# That name is linked into the frame binaries and is not an interpreter.
scan_python() {
    _tree=$1
    _hit=$T/python.hit
    : > "$_hit"
    find "$_tree" -type f -print0 \
        | xargs -0 grep -a -l -i -E '(^|[^A-Za-z])python' > "$_hit" 2>/dev/null || true
    if [ -s "$_hit" ]; then
        cat "$_hit" >&2
        fail "python text in $_tree"
    fi
    if find "$_tree" -type f \( -name 'python' -o -name 'python3' -o -name 'python3.*' \) | grep -q .; then
        fail "python binary name in $_tree"
    fi
}

# Print one line per predicate. Runs with ROOT unset and a busybox PATH.
eval_arming() {
    _tree=$1
    env -i \
        PATH="$T/bb" \
        HOME=/tmp \
        TMPDIR="${TMPDIR:-/tmp}" \
        PF_ARM_LOG="$T/arming-eval.log" \
        LC_ALL=C \
        sh -c '
            set -eu
            tree=$1
            lib=$tree/usr/lib/pf1007/installer/lib
            unset ROOT || true
            unset PF_INSTALLER_TEST || true
            unset PF_SD_ENV_VERIFIED || true
            unset PF_SD_FW_ENV_CONFIG || true
            unset PF_BOOT0_ARM_PIN || true
            unset PF_BOOT0_PIN || true
            unset PF_EMMC_BOOT0 || true
            unset PF_BUILDINFO || true
            export PF_LIB=$lib
            export PF_LOG=$PF_ARM_LOG
            : > "$PF_LOG"
            # shellcheck disable=SC1090
            . "$lib/common.sh"
            # shellcheck disable=SC1090
            . "$lib/emmc-write.sh"
            if pf_emmc_sd_env_verified; then
                printf "%s\n" "sd_env_verified=1"
            else
                printf "%s\n" "sd_env_verified=0"
            fi
            if pf_emmc_boot0_pin_armed; then
                printf "%s\n" "pin_armed=1"
            else
                printf "%s\n" "pin_armed=0"
            fi
            if pf_emmc_arming_allowed; then
                printf "%s\n" "arming_allowed=1"
            else
                printf "%s\n" "arming_allowed=0"
            fi
            _mode=$(pf_emmc_mode) || _mode=fail
            printf "%s\n" "mode=${_mode}"
        ' sh "$_tree"
}

expect_armed() {
    _name=$1
    _out=$2
    grep -F -x -q "sd_env_verified=1" "$_out" || fail "$_name sd_env_verified"
    grep -F -x -q "pin_armed=1" "$_out" || fail "$_name pin_armed"
    grep -F -x -q "arming_allowed=1" "$_out" || fail "$_name arming_allowed"
    grep -F -x -q "mode=uboot" "$_out" || fail "$_name mode"
    printf '%s\n' "ok $_name"
}

expect_line() {
    _name=$1
    _line=$2
    _out=$3
    grep -F -x -q "$_line" "$_out" || fail "$_name wanted $_line"
    printf '%s\n' "ok $_name"
}

copy_tree() {
    _from=$1
    _to=$2
    mkdir -p "$_to"
    cp -a "$_from/." "$_to/"
}

# Commit pin and the installer constant stay the published value.
_pin_file=$(tr -d ' \n\r\t' < "$ROOT/image/uboot/boot0.sha256")
[ "$_pin_file" = "$PIN" ] || fail "boot0 pin file changed"
if ! grep -F -q "PF_EMMC_ARM_BOOT0_SHA256=$PIN" "$ROOT/image/installer/lib/emmc-write.sh"; then
    fail "installer pin constant changed"
fi
if grep -F -q '$ROOT/image/installer/lib/sd-fw_env.config' \
    "$ROOT/image/installer/lib/emmc-write.sh"; then
    fail "production config still falls back to ROOT"
fi
if ! grep -F -q 'u-boot-emmc.bin' "$ROOT/image/pack-boot.sh" \
    || ! grep -F -q 'boot0.sha256' "$ROOT/image/pack-boot.sh" \
    || ! grep -F -q 'PF_VERSION' "$ROOT/image/pack-boot.sh"; then
    fail "pack-boot does not stage the release files"
fi
printf '%s\n' "ok pin and pack rules"

bb_path "$ROOT/image/initramfs/busybox.config" "$T/bb"

stage_source=$T/source
mkdir -p "$stage_source"
pack_stage "$ROOT" "$stage_source"
scan_python "$stage_source"
if [ ! -f "$stage_source/usr/lib/pf1007/installer/lib/sd-fw_env.config" ]; then
    fail "packed stage is missing sd-fw_env.config"
fi
eval_arming "$stage_source" > "$T/source.eval"
expect_armed "source pack" "$T/source.eval"

# config removed
copy_tree "$stage_source" "$T/nocfg"
rm -f "$T/nocfg/usr/lib/pf1007/installer/lib/sd-fw_env.config"
eval_arming "$T/nocfg" > "$T/nocfg.eval"
expect_line "config removed" "sd_env_verified=0" "$T/nocfg.eval"
expect_line "config removed arming" "arming_allowed=0" "$T/nocfg.eval"

# record broken
copy_tree "$stage_source" "$T/badrec"
printf 'name=uboot.env\nsize=65536\ncrc=bad\nmeasured_by=owner\n' \
    > "$T/badrec/usr/lib/pf1007/sd-env.verified"
eval_arming "$T/badrec" > "$T/badrec.eval"
expect_line "record broken" "sd_env_verified=0" "$T/badrec.eval"
expect_line "record broken arming" "arming_allowed=0" "$T/badrec.eval"

# pin broken
copy_tree "$stage_source" "$T/badpin"
printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
    > "$T/badpin/usr/lib/pf1007/boot0.sha256"
eval_arming "$T/badpin" > "$T/badpin.eval"
expect_line "pin broken" "pin_armed=0" "$T/badpin.eval"
expect_line "pin broken arming" "arming_allowed=0" "$T/badpin.eval"
expect_line "pin broken record still verifies" "sd_env_verified=1" "$T/badpin.eval"

# symlink record
copy_tree "$stage_source" "$T/link"
mv "$T/link/usr/lib/pf1007/sd-env.verified" "$T/link/usr/lib/pf1007/sd-env.verified.real"
ln -s sd-env.verified.real "$T/link/usr/lib/pf1007/sd-env.verified"
eval_arming "$T/link" > "$T/link.eval"
expect_line "symlink record" "sd_env_verified=0" "$T/link.eval"
expect_line "symlink arming" "arming_allowed=0" "$T/link.eval"

# need_release: firmware stays required. A static release image has no
# firmware directory; first boot fills it. The predicate passes only on
# that post-extract shape, and fails closed without the directory or the pin.
mkdir -p "$T/need-pass/firmware"
for _rel in zImage sun8i-a33-pf1007-emmc.dtb uInitrd boot.scr boot-emmc.scr \
    VERSION u-boot-emmc.bin boot0.sha256; do
    printf 'x\n' > "$T/need-pass/$_rel"
done
printf 'x\n' > "$T/need-pass/firmware/marker"
env -i PATH="$T/bb" HOME=/tmp TMPDIR="${TMPDIR:-/tmp}" PF_ARM_LOG="$T/need.log" LC_ALL=C \
    sh -c '
        set -eu
        lib=$1
        p1=$2
        unset ROOT || true
        unset PF_INSTALLER_TEST || true
        export PF_LIB=$lib
        export PF_P1=$p1
        export PF_LOG=$PF_ARM_LOG
        : > "$PF_LOG"
        . "$lib/common.sh"
        . "$lib/emmc-write.sh"
        if pf_emmc_need_release; then
            printf "%s\n" need=1
        else
            printf "%s\n" need=0
        fi
    ' sh "$stage_source/usr/lib/pf1007/installer/lib" "$T/need-pass" > "$T/need-pass.out"
grep -F -x -q "need=1" "$T/need-pass.out" || fail "need_release did not pass with firmware"
rm -rf "$T/need-pass/firmware"
env -i PATH="$T/bb" HOME=/tmp TMPDIR="${TMPDIR:-/tmp}" PF_ARM_LOG="$T/need.log" LC_ALL=C \
    sh -c '
        set -eu
        lib=$1
        p1=$2
        unset ROOT || true
        unset PF_INSTALLER_TEST || true
        export PF_LIB=$lib
        export PF_P1=$p1
        export PF_LOG=$PF_ARM_LOG
        : > "$PF_LOG"
        . "$lib/common.sh"
        . "$lib/emmc-write.sh"
        if pf_emmc_need_release; then
            printf "%s\n" need=1
        else
            printf "%s\n" need=0
        fi
    ' sh "$stage_source/usr/lib/pf1007/installer/lib" "$T/need-pass" > "$T/need-nofw.out"
grep -F -x -q "need=0" "$T/need-nofw.out" || fail "need_release passed without firmware"
rm -f "$T/need-pass/boot0.sha256"
mkdir -p "$T/need-pass/firmware"
printf 'x\n' > "$T/need-pass/firmware/marker"
env -i PATH="$T/bb" HOME=/tmp TMPDIR="${TMPDIR:-/tmp}" PF_ARM_LOG="$T/need.log" LC_ALL=C \
    sh -c '
        set -eu
        lib=$1
        p1=$2
        unset ROOT || true
        unset PF_INSTALLER_TEST || true
        export PF_LIB=$lib
        export PF_P1=$p1
        export PF_LOG=$PF_ARM_LOG
        : > "$PF_LOG"
        . "$lib/common.sh"
        . "$lib/emmc-write.sh"
        if pf_emmc_need_release; then
            printf "%s\n" need=1
        else
            printf "%s\n" need=0
        fi
    ' sh "$stage_source/usr/lib/pf1007/installer/lib" "$T/need-pass" > "$T/need-nopin.out"
grep -F -x -q "need=0" "$T/need-nopin.out" || fail "need_release passed without boot0.sha256"
printf '%s\n' "ok need_release"

if [ -z "$IMAGE" ]; then
    printf '%s\n' "check_image_arming ok"
    exit 0
fi

if [ ! -d "$IMAGE" ]; then
    fail "image dir missing: $IMAGE"
fi
UINITRD=$IMAGE/uInitrd
P1=$IMAGE/p1
[ -f "$UINITRD" ] || fail "missing $UINITRD"
[ -d "$P1" ] || fail "missing $P1"
if [ -d "$P1/firmware" ]; then
    fail "release p1 contains firmware"
fi
for _rel in VERSION u-boot-emmc.bin boot0.sha256; do
    if [ -L "$P1/$_rel" ] || [ ! -f "$P1/$_rel" ]; then
        fail "p1 missing $_rel"
    fi
done
_stamp=$(sed -n 's/^PF_VERSION_STAMP=//p' "$ROOT/image/common.sh")
_ver=$(tr -d '\n' < "$P1/VERSION")
[ "$_ver" = "$_stamp" ] || fail "VERSION is $_ver want $_stamp"
_sz=$(wc -c < "$P1/boot0.sha256" | tr -d ' ')
[ "$_sz" -eq 32 ] || fail "p1 boot0.sha256 is $_sz bytes"
_raw=$(od -An -tx1 "$P1/boot0.sha256" | tr -d ' \n\t' | tr 'A-F' 'a-f')
_hash=$(sha256sum "$P1/u-boot-emmc.bin" | awk '{ print $1 }')
[ "$_raw" = "$PIN" ] || fail "p1 pin bytes differ"
[ "$_hash" = "$PIN" ] || fail "u-boot-emmc.bin hash $_hash"
printf '%s\n' "ok image p1 release files"

# Post-extract shape: the three release files plus a non-vendor marker.
mkdir -p "$T/image-p1"
cp -a "$P1/." "$T/image-p1/"
mkdir -p "$T/image-p1/firmware"
printf 'x\n' > "$T/image-p1/firmware/marker"
for _rel in zImage sun8i-a33-pf1007-emmc.dtb uInitrd boot.scr boot-emmc.scr; do
    [ -f "$T/image-p1/$_rel" ] || fail "p1 missing $_rel"
done
env -i PATH="$T/bb" HOME=/tmp TMPDIR="${TMPDIR:-/tmp}" PF_ARM_LOG="$T/need.log" LC_ALL=C \
    sh -c '
        set -eu
        lib=$1
        p1=$2
        unset ROOT || true
        unset PF_INSTALLER_TEST || true
        export PF_LIB=$lib
        export PF_P1=$p1
        export PF_LOG=$PF_ARM_LOG
        : > "$PF_LOG"
        . "$lib/common.sh"
        . "$lib/emmc-write.sh"
        if pf_emmc_need_release; then
            printf "%s\n" need=1
        else
            printf "%s\n" need=0
        fi
    ' sh "$stage_source/usr/lib/pf1007/installer/lib" "$T/image-p1" > "$T/image-need.out"
grep -F -x -q "need=1" "$T/image-need.out" || fail "image need_release"
printf '%s\n' "ok image need_release"

"$ROOT/tools/emmc-arming-status.sh" "$UINITRD" "$P1" > "$T/image.status"
grep -F -x -q "sd_env_record=ok" "$T/image.status" || fail "image status record"
grep -F -x -q "boot0_pin=ok" "$T/image.status" || fail "image status pin"
grep -F -x -q "ARMING_DANGEROUS=1" "$T/image.status" || fail "image status arming"
printf '%s\n' "ok image status"

_mag=$(od -An -tx1 -N4 "$UINITRD" | tr -d ' \n' | tr 'A-F' 'a-f')
case $_mag in
    27051956)
        dd if="$UINITRD" of="$T/payload.gz" bs=64 skip=1 status=none
        gzip -dc "$T/payload.gz" > "$T/initrd.cpio"
        ;;
    *) fail "uInitrd magic $_mag" ;;
esac
mkdir -p "$T/unpacked"
set +e
(cd "$T/unpacked" && cpio -idm --quiet --no-absolute-filenames < "$T/initrd.cpio") \
    >"$T/cpio.err" 2>&1
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    if grep -v -E 'mknod|Operation not permitted|privileged' "$T/cpio.err" | grep -q .; then
        fail "uInitrd unpack failed"
    fi
fi
scan_python "$T/unpacked"
eval_arming "$T/unpacked" > "$T/image.eval"
expect_armed "unpacked uInitrd" "$T/image.eval"

copy_tree "$T/unpacked" "$T/img-nocfg"
rm -f "$T/img-nocfg/usr/lib/pf1007/installer/lib/sd-fw_env.config"
eval_arming "$T/img-nocfg" > "$T/img-nocfg.eval"
expect_line "image config removed" "sd_env_verified=0" "$T/img-nocfg.eval"

copy_tree "$T/unpacked" "$T/img-badrec"
printf 'name=uboot.env\nsize=65536\ncrc=bad\nmeasured_by=owner\n' \
    > "$T/img-badrec/usr/lib/pf1007/sd-env.verified"
eval_arming "$T/img-badrec" > "$T/img-badrec.eval"
expect_line "image record broken" "sd_env_verified=0" "$T/img-badrec.eval"

copy_tree "$T/unpacked" "$T/img-badpin"
printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
    > "$T/img-badpin/usr/lib/pf1007/boot0.sha256"
eval_arming "$T/img-badpin" > "$T/img-badpin.eval"
expect_line "image pin broken" "pin_armed=0" "$T/img-badpin.eval"

copy_tree "$T/unpacked" "$T/img-link"
mv "$T/img-link/usr/lib/pf1007/sd-env.verified" "$T/img-link/usr/lib/pf1007/sd-env.verified.real"
ln -s sd-env.verified.real "$T/img-link/usr/lib/pf1007/sd-env.verified"
eval_arming "$T/img-link" > "$T/img-link.eval"
expect_line "image symlink" "sd_env_verified=0" "$T/img-link.eval"

printf '%s\n' "check_image_arming ok"
