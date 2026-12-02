#!/bin/sh
# Read-only arming status. Stages a device-shaped layout in mktemp and
# sources the real installer helpers. Writes nothing in the tree.
set -eu
umask 022

T=
cleanup() {
    if [ -n "${T:-}" ]; then
        rm -rf "$T"
    fi
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM
trap 'cleanup; exit 129' HUP

die() {
    printf '%s\n' "emmc-arming-status: $*" >&2
    exit 2
}

if [ $# -gt 1 ]; then
    die "usage: emmc-arming-status.sh [repo-root]"
fi

if [ $# -eq 1 ]; then
    ROOT=$1
else
    ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
fi
ROOT=$(CDPATH= cd -- "$ROOT" && pwd) || die "repo-root is not a directory"

if [ ! -f "$ROOT/image/installer/lib/emmc-write.sh" ]; then
    die "missing image/installer/lib/emmc-write.sh"
fi
if [ ! -f "$ROOT/image/installer/lib/common.sh" ]; then
    die "missing image/installer/lib/common.sh"
fi
if [ ! -f "$ROOT/image/installer/lib/sd-fw_env.config" ]; then
    die "missing image/installer/lib/sd-fw_env.config"
fi
if [ -L "$ROOT/image/uboot/boot0.sha256" ]; then
    die "image/uboot/boot0.sha256 is a symlink"
fi
if [ ! -f "$ROOT/image/uboot/boot0.sha256" ]; then
    die "missing image/uboot/boot0.sha256"
fi

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-arming-status.XXXXXX") || die "mktemp failed"

STAGE=$T/usr/lib/pf1007
mkdir -p "$STAGE/installer/lib"
cp "$ROOT/image/uboot/boot0.sha256" "$STAGE/boot0.sha256"
cp "$ROOT/image/installer/lib/sd-fw_env.config" "$STAGE/installer/lib/sd-fw_env.config"
_src=$ROOT/image/installer/lib/sd-env.verified
if [ -L "$_src" ]; then
    :
elif [ -f "$_src" ]; then
    cp "$_src" "$STAGE/sd-env.verified"
fi

unset PF_INSTALLER_TEST || true
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true
unset PF_BROM_SD_FIRST || true
unset PF_SD_FW_ENV_CONFIG || true

export PF_LIB=$STAGE/installer/lib
export PF_LOG=$T/log
: > "$PF_LOG"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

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
# Static: this tree derives the SD-boot proof at runtime.
printf 'brom_proof_producer=runtime\n'
# mutation-anchor: arming-status-danger
if pf_emmc_arming_allowed; then
    printf 'ARMING_DANGEROUS=1\n'
else
    printf 'ARMING_DANGEROUS=0\n'
fi
# mutation-anchor: arming-status-danger-end
# Static. This tree's kernel release is one-way and in memory only.
printf 'rw_release=kernel-one-way\n'
exit 0
