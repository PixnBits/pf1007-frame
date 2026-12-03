#!/bin/sh
# Production SD-boot proof is derived from the command line, sysfs, and
# the p1 mount. A pre-existing brom-sd-first file is not proof.
# Fixtures are regular files. Nothing here opens /dev or sets the
# one-shot boot0 flag.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"

bad=0
note() {
    printf '%s\n' "FAIL $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        cat "$PF_LOG" >&2 || true
    fi
    bad=1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-sdproof.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

PF_LOG=$T/proof.log
PF_SCREEN=$T/screen.txt
PF_P1=$T/p1
PF_P4=$T/p4
export PF_LOG PF_SCREEN PF_P1 PF_P4
mkdir -p "$PF_P1/firstboot" "$PF_P1/install" "$PF_P4"
printf 'PF_EMMC_BOOT0=uboot\n' > "$PF_P1/BUILDINFO"
: > "$PF_LOG"
: > "$PF_SCREEN"

pf_firstboot_dir() {
    printf '%s\n' "${PF_P1:?}/firstboot"
}

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

unset PF_INSTALLER_TEST || true
unset PF_BROM_SD_FIRST || true
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true
export PF_EMMC_BOOT0=uboot

marker=$PF_P1/firstboot/brom-sd-first

prod_env() {
    unset PF_INSTALLER_TEST || true
    unset PF_BROM_SD_FIRST || true
    rm -f "$marker"
    : > "$PF_LOG"
}

expect_yes() {
    _ey=$1
    prod_env
    if ! pf_emmc_proof; then
        note "$_ey: proof refused"
        return 0
    fi
    if ! grep -F -x -q "boot proof: ok" "$PF_LOG"; then
        note "$_ey: log missing boot proof: ok"
        return 0
    fi
    printf '%s\n' "ok $_ey"
}

expect_no() {
    _en=$1
    prod_env
    if pf_emmc_proof; then
        note "$_en: proof accepted"
        return 0
    fi
    printf '%s\n' "ok $_en"
}

write_cmd() {
    printf '%s\n' "$1" > "$PF_PROC/cmdline"
}

# Good: bootdev 0, script mmc:0, SD on 1c0f000.mmc, p1 mounted.
if ! pf_boot_proof_plant "$T/proof"; then
    note "plant good"
else
    expect_yes "good runtime evidence"
fi

# Marker plus an eMMC boot is not proof.
if pf_boot_proof_plant "$T/proof" 1 mmc:0 SD 1c0f000.mmc mounted; then
    prod_env
    printf 'sd-before-emmc\n' > "$marker"
    if pf_emmc_proof; then
        note "marker plus bootdev 1: proof accepted"
    else
        printf '%s\n' "ok marker plus bootdev 1"
    fi
else
    note "plant bootdev 1"
fi

# The marker file alone, with no boot tokens, is not proof.
if pf_boot_proof_none "$T/proof"; then
    prod_env
    printf 'sd-before-emmc\n' > "$marker"
    if pf_emmc_proof; then
        note "marker alone: proof accepted"
    else
        printf '%s\n' "ok marker alone"
    fi
else
    note "plant none"
fi

# Marker plus a script from mmc 1.
if pf_boot_proof_plant "$T/proof" 0 mmc:1 SD 1c0f000.mmc mounted; then
    prod_env
    printf 'sd-before-emmc\n' > "$marker"
    if pf_emmc_proof; then
        note "marker plus script mmc:1: proof accepted"
    else
        printf '%s\n' "ok marker plus script mmc:1"
    fi
else
    note "plant script mmc:1"
fi

# Empty bootdev (FEL). Script, sysfs, and the mount are otherwise good.
if pf_boot_proof_plant "$T/proof"; then
    write_cmd "pf_uboot_bootdev= pf_uboot_script=mmc:0"
    expect_no "bootdev empty"
else
    note "plant empty bootdev"
fi

# Two bootdev tokens.
if pf_boot_proof_plant "$T/proof"; then
    write_cmd "pf_uboot_bootdev=0 pf_uboot_bootdev=1 pf_uboot_script=mmc:0"
    expect_no "duplicate bootdev"
else
    note "plant duplicate bootdev"
fi

if pf_boot_proof_plant "$T/proof"; then
    write_cmd "pf_uboot_bootdev=00 pf_uboot_script=mmc:0"
    expect_no "bootdev 00"
    write_cmd "pf_uboot_bootdev=0x0 pf_uboot_script=mmc:0"
    expect_no "bootdev 0x0"
fi

# Sysfs rejects.
if pf_boot_proof_plant "$T/proof" 0 mmc:0 MMC 1c0f000.mmc mounted; then
    expect_no "sysfs type MMC"
else
    note "plant type MMC"
fi
if pf_boot_proof_plant "$T/proof" 0 mmc:0 SD 1c11000.mmc mounted; then
    expect_no "sysfs host 1c11000"
else
    note "plant host 1c11000"
fi
if pf_boot_proof_plant "$T/proof" 0 mmc:0 SD 1c12000.mmc mounted; then
    expect_no "sysfs host 1c12000"
else
    note "plant host 1c12000"
fi
if pf_boot_proof_plant "$T/proof"; then
    PF_EMMC_NAME=$PF_SD_NAME
    export PF_EMMC_NAME
    expect_no "sd name equals emmc name"
    PF_EMMC_NAME=mmcblk2
    export PF_EMMC_NAME
fi

# Mount rejects.
if pf_boot_proof_plant "$T/proof" 0 mmc:0 SD 1c0f000.mmc absent; then
    expect_no "p1 not mounted"
else
    note "plant mount absent"
fi
if pf_boot_proof_plant "$T/proof" 0 mmc:0 SD 1c0f000.mmc other; then
    expect_no "p1 mounted from another source"
else
    note "plant mount other"
fi

# The test-only env shortcut is not proof in production.
if pf_boot_proof_none "$T/proof"; then
    prod_env
    export PF_BROM_SD_FIRST=1
    if pf_emmc_proof; then
        note "brom env in production: proof accepted"
    else
        printf '%s\n' "ok brom env in production"
    fi
    unset PF_BROM_SD_FIRST || true
else
    note "plant brom env"
fi

# Test mode keeps the env shortcut and the marker, and otherwise uses
# the same runtime derivation.
if pf_boot_proof_none "$T/proof"; then
    export PF_INSTALLER_TEST=1
    export PF_BROM_SD_FIRST=1
    rm -f "$marker"
    : > "$PF_LOG"
    if ! pf_emmc_proof; then
        note "test mode env shortcut refused"
    else
        printf '%s\n' "ok test mode env shortcut"
    fi
    unset PF_BROM_SD_FIRST || true
    printf 'sd-before-emmc\n' > "$marker"
    : > "$PF_LOG"
    if ! pf_emmc_proof; then
        note "test mode marker refused"
    else
        printf '%s\n' "ok test mode marker"
    fi
    rm -f "$marker"
    unset PF_INSTALLER_TEST || true
fi
if pf_boot_proof_plant "$T/proof"; then
    export PF_INSTALLER_TEST=1
    unset PF_BROM_SD_FIRST || true
    rm -f "$marker"
    : > "$PF_LOG"
    if ! pf_emmc_proof; then
        note "test mode runtime evidence refused"
    else
        printf '%s\n' "ok test mode runtime evidence"
    fi
    unset PF_INSTALLER_TEST || true
fi

# User path. Staged record and pin. The node stays a regular file unless
# the positive case stubs it.
mkdir -p "$T/lib/installer/lib"
cp "$ROOT/image/installer/lib/sd-fw_env.config" "$T/lib/installer/lib/sd-fw_env.config"
cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
{
    printf 'name=uboot.env\n'
    printf 'size=65536\n'
    printf 'crc=ok\n'
    printf 'measured_by=owner\n'
} > "$T/lib/sd-env.verified"
export PF_LIB=$T/lib/installer/lib
printf 'plain\n' > "$T/node"
export PF_EMMC_NAME=mmcblk2
export PF_EMMC_DEV=$T/node

expect_path() {
    _ep_name=$1
    _ep_msg=$2
    : > "$PF_LOG"
    if pf_emmc_user_path >/dev/null 2>"$T/path.err"; then
        note "$_ep_name: path accepted"
        return 0
    fi
    if ! grep -F -q "$_ep_msg" "$PF_LOG"; then
        note "$_ep_name: log missing $_ep_msg"
        return 0
    fi
    printf '%s\n' "ok $_ep_name"
}

unset PF_INSTALLER_TEST || true
if pf_boot_proof_plant "$T/proof"; then
    rm -f "$T/lib/sd-env.verified"
    expect_path "proof ok record missing" "not armed"
    {
        printf 'name=uboot.env\n'
        printf 'size=65536\n'
        printf 'crc=ok\n'
        printf 'measured_by=owner\n'
    } > "$T/lib/sd-env.verified"
fi

if pf_boot_proof_plant "$T/proof"; then
    printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
        > "$T/lib/boot0.sha256"
    expect_path "proof ok pin wrong" "not armed"
    cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
fi

if pf_boot_proof_plant "$T/proof" 1 mmc:0 SD 1c0f000.mmc mounted; then
    printf 'sd-before-emmc\n' > "$marker"
    expect_path "record and pin but marker bootdev 1" "no proof"
    rm -f "$marker"
fi

if pf_boot_proof_plant "$T/proof"; then
    rm -f "$marker"
    unset PF_INSTALLER_TEST || true
    pf_emmc_prod_node_ok() {
        [ "$PF_EMMC_DEV" = "$T/node" ] && [ "$PF_EMMC_NAME" = mmcblk2 ]
    }
    pf_path_is_block() {
        [ "$1" = "$T/node" ]
    }
    pf_emmc_user_rdev() {
        if [ "$1" != "$T/node" ]; then
            return 1
        fi
        printf '179:16\n'
    }
    : > "$PF_LOG"
    if ! pf_emmc_user_path >/dev/null; then
        note "all ok: path refused"
    elif grep -F -q "not armed" "$PF_LOG" || grep -F -q "no proof" "$PF_LOG"; then
        note "all ok: stopped at arming or proof"
    else
        printf '%s\n' "ok all ok passes proof"
    fi
fi

# Boot0 step. A marker alone stops at the proof. The setter is not called.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
pf_die() {
    pf_log "FAIL $1 $2 $3"
    exit 1
}
: > "$T/setter.log"
pf_emmc_boot0_request() {
    printf '%s\n' request >> "$T/setter.log"
    return 1
}
pf_emmc_boot0_env_op() {
    printf '%s\n' "op ${1:-}" >> "$T/setter.log"
    return 1
}
if pf_boot_proof_none "$T/proof"; then
    printf 'sd-before-emmc\n' > "$marker"
    unset PF_INSTALLER_TEST || true
    unset PF_BROM_SD_FIRST || true
    : > "$PF_LOG"
    set +e
    (
        unset PF_INSTALLER_TEST || true
        unset PF_BROM_SD_FIRST || true
        pf_emmc_step_boot0
    ) >"$T/step.out" 2>"$T/step.err"
    _src=$?
    set -e
    if [ "$_src" -eq 0 ]; then
        note "boot0 marker alone: step returned 0"
    elif [ -s "$T/setter.log" ]; then
        note "boot0 marker alone: setter ran"
    elif [ -e "$PF_P4/uboot.env" ]; then
        note "boot0 marker alone: env file created"
    elif ! grep -F -q "boot0 proof" "$PF_LOG"; then
        note "boot0 marker alone: log missing boot0 proof"
    else
        printf '%s\n' "ok boot0 marker alone"
    fi
else
    note "plant boot0 none"
fi

if [ "$bad" -ne 0 ]; then
    printf '%s\n' "test_emmc_boot_proof: $bad failed" >&2
    exit 1
fi
echo "test_emmc_boot_proof ok"
