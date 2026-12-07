#!/bin/sh
# Read-only arming status of a packed initramfs.
# Unpacks uInitrd, then runs the packed installer helpers with env -i,
# ROOT unset, and PATH limited to applets enabled in busybox.config.
# Does not copy files out of the source tree and does not write a device.
set -eu
umask 022

die() {
    printf '%s\n' "emmc-arming-status: $*" >&2
    exit 2
}

bb_path() {
    _cfg=$1
    _dest=$2
    _bb=$(command -v busybox) || die "busybox is not on PATH"
    cp "$_bb" "$_dest/busybox"
    chmod 755 "$_dest/busybox"
    "$_bb" --list | while IFS= read -r _ap; do
        [ -n "$_ap" ] || continue
        case $_ap in
            busybox) continue ;;
            sh) _key=CONFIG_SH_IS_ASH ;;
            \[) _key=CONFIG_TEST ;;
            *)
                _key=CONFIG_$(printf '%s' "$_ap" | tr 'a-z-' 'A-Z_')
                ;;
        esac
        if grep -F -x -q "${_key}=y" "$_cfg"; then
            ln -s busybox "$_dest/$_ap"
        elif [ "$_ap" = sh ] && grep -F -x -q 'CONFIG_SH_IS_HUSH=y' "$_cfg"; then
            ln -s busybox "$_dest/$_ap"
        fi
    done
    for _need in awk crc32 xxd od dd cmp sort chmod mkdir mv dirname cat tr \
        cut wc stat sha256sum grep sed head find mktemp cp rm gzip gunzip cpio; do
        if [ ! -x "$_dest/$_need" ]; then
            die "busybox applet $_need is not enabled"
        fi
    done
}

unpack_initrd() {
    _file=$1
    _root=$2
    _work=$3
    if [ -L "$_file" ] || [ ! -f "$_file" ]; then
        die "uInitrd is not a regular file"
    fi
    _mag=$(od -An -tx1 -N4 "$_file" | tr -d ' \n' | tr 'A-F' 'a-f')
    case $_mag in
        27051956)
            dd if="$_file" of="$_work/payload.gz" bs=64 skip=1 status=none
            gzip -dc "$_work/payload.gz" > "$_work/initrd.cpio"
            ;;
        1f8b*)
            gzip -dc "$_file" > "$_work/initrd.cpio"
            ;;
        30373037)
            cp "$_file" "$_work/initrd.cpio"
            ;;
        *)
            die "uInitrd is not mkimage, gzip, or newc cpio"
            ;;
    esac
    mkdir -p "$_root"
    set +e
    if cpio --help 2>&1 | grep -q no-absolute-filenames; then
        (cd "$_root" && cpio -idm --quiet --no-absolute-filenames \
            < "$_work/initrd.cpio") >"$_work/cpio.err" 2>&1
    else
        (cd "$_root" && cpio -id < "$_work/initrd.cpio") >"$_work/cpio.err" 2>&1
    fi
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        if grep -v -E 'mknod|Operation not permitted|privileged|Removing leading' \
            "$_work/cpio.err" | grep -q .; then
            die "cpio unpack failed"
        fi
    fi
}

predicates() {
    _root=$1
    _p1=${2:-}
    _lib=$_root/usr/lib/pf1007/installer/lib
    if [ ! -f "$_lib/emmc-write.sh" ] || [ -L "$_lib/emmc-write.sh" ]; then
        die "unpacked tree has no installer"
    fi
    if [ ! -f "$_lib/common.sh" ] || [ -L "$_lib/common.sh" ]; then
        die "unpacked tree has no installer common.sh"
    fi
    if command -v python3 >/dev/null 2>&1 || command -v python >/dev/null 2>&1; then
        die "python is on PATH"
    fi
    unset ROOT || true
    unset PF_INSTALLER_TEST || true
    unset PF_SD_ENV_VERIFIED || true
    unset PF_BOOT0_ARM_PIN || true
    unset PF_BOOT0_PIN || true
    unset PF_BROM_SD_FIRST || true
    unset PF_SD_FW_ENV_CONFIG || true
    unset PF_EMMC_BOOT0 || true
    unset PF_BUILDINFO || true
    export PF_LIB=$_lib
    # Keep the log inside the caller's work directory. A file written
    # directly under TMPDIR fails the make-test leftover scan.
    export PF_LOG=${_root%/*}/status.log
    : > "$PF_LOG"
    # shellcheck disable=SC1091
    . "$_lib/common.sh"
    # shellcheck disable=SC1091
    . "$_lib/emmc-write.sh"
    _rec_path=$(pf_emmc_sd_env_record_path) || die "no record path"
    if [ -L "$_rec_path" ]; then
        rec=invalid
    elif [ ! -e "$_rec_path" ]; then
        rec=absent
    elif pf_emmc_sd_env_verified; then
        rec=ok
    else
        rec=invalid
    fi
    if pf_emmc_boot0_pin_armed; then
        pin=ok
    else
        pin=mismatch
    fi
    printf 'sd_env_record=%s\n' "$rec"
    printf 'boot0_pin=%s\n' "$pin"
    printf 'brom_proof_producer=runtime\n'
    # mutation-anchor: arming-status-danger
    if pf_emmc_arming_allowed; then
        printf 'ARMING_DANGEROUS=1\n'
    else
        printf 'ARMING_DANGEROUS=0\n'
    fi
    # mutation-anchor: arming-status-danger-end
    printf 'rw_release=kernel-one-way\n'
    if [ -z "$_p1" ]; then
        return 0
    fi
    if [ ! -d "$_p1" ] || [ -L "$_p1" ]; then
        die "p1 is not a directory"
    fi
    for _rel in VERSION u-boot-emmc.bin boot0.sha256; do
        if [ -L "$_p1/$_rel" ] || [ ! -f "$_p1/$_rel" ]; then
            die "p1 missing $_rel"
        fi
    done
    _psz=$(wc -c < "$_p1/boot0.sha256" | tr -d ' ')
    if [ "$_psz" -ne 32 ]; then
        die "p1 boot0.sha256 is not 32 bytes"
    fi
    _got=$(sha256sum "$_p1/u-boot-emmc.bin" | awk '{ print $1 }')
    _pin=$(od -An -tx1 "$_p1/boot0.sha256" | tr -d ' \n\t' | tr 'A-F' 'a-f')
    if [ "$_got" != "$_pin" ] || [ "$_got" != "$PF_EMMC_ARM_BOOT0_SHA256" ]; then
        die "p1 u-boot-emmc.bin does not match the boot0 pin"
    fi
    return 0
}

if [ "${1:-}" = --predicates ]; then
    predicates "$2" "${3:-}"
    exit 0
fi

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    die "usage: emmc-arming-status.sh <uInitrd> [p1-dir]"
fi

SCRIPT=$(CDPATH= cd -- "$(dirname "$0")" && pwd)/$(basename "$0")
REPO=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
CFG=$REPO/image/initramfs/busybox.config
if [ ! -f "$CFG" ]; then
    die "missing $CFG"
fi
UINITRD=$(CDPATH= cd -- "$(dirname "$1")" && pwd)/$(basename "$1")
P1=
if [ $# -eq 2 ]; then
    P1=$(CDPATH= cd -- "$2" && pwd)
fi

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-arming-status.XXXXXX") || die "mktemp failed"
cleanup() {
    if [ -n "${T:-}" ]; then
        rm -rf "$T"
    fi
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM
trap 'cleanup; exit 129' HUP

unpack_initrd "$UINITRD" "$T/root" "$T"
mkdir -p "$T/bb"
bb_path "$CFG" "$T/bb"

# The predicate shell must not see ROOT, a host python, or this repo.
env -i \
    PATH="$T/bb" \
    HOME=/tmp \
    TMPDIR="${TMPDIR:-/tmp}" \
    LC_ALL=C \
    sh "$SCRIPT" --predicates "$T/root" ${P1:+"$P1"}
exit $?
