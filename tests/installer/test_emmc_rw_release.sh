#!/bin/sh
# Installer knob for the one-way kernel release. Fake sysfs and proc only.
# The knob file is never a device node. A successful store is modelled by
# the token reader: bytes "release" become "rw", which is what the kernel
# show path does after the store.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"

fail() {
    printf '%s\n' "test_emmc_rw_release: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        cat "$PF_LOG" >&2 || true
    fi
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-rw-release.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

pf_firstboot_dir() {
    printf '%s\n' "${PF_P1:?}/firstboot"
}

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

pf_log() {
    printf '%s\n' "$1" >> "$PF_LOG"
}

pf_die() {
    pf_log "FAIL $1 $2 $3"
    exit 1
}

PF_LOG=$T/release.log
PF_SCREEN=$T/screen.txt
PF_P1=$T/p1
PF_P4=$T/p4
export PF_LOG PF_SCREEN PF_P1 PF_P4
: > "$PF_LOG"
: > "$PF_SCREEN"
mkdir -p "$PF_P1/firstboot" "$PF_P4" "$T/lib/installer/lib"
printf 'PF_EMMC_BOOT0=uboot\n' > "$PF_P1/BUILDINFO"
printf 'node\n' > "$T/node"
printf 'other\n' > "$T/other"

{
    printf 'name=uboot.env\n'
    printf 'size=65536\n'
    printf 'crc=ok\n'
    printf 'measured_by=owner\n'
} > "$T/record.good"
cp "$ROOT/image/installer/lib/sd-fw_env.config" "$T/lib/installer/lib/sd-fw_env.config"
cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
cp "$T/record.good" "$T/lib/sd-env.verified"
export PF_LIB=$T/lib/installer/lib
export PF_EMMC_BOOT0=uboot
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true
unset PF_BROM_SD_FIRST || true
unset PF_INSTALLER_TEST || true

KNOB=
ORDER=$T/order
PAYLOADS=$T/payloads
: > "$ORDER"
: > "$PAYLOADS"

knob_hex() {
    od -An -tx1 "$KNOB" | tr -d ' \n\t' | tr 'A-F' 'a-f'
}

want_hex() {
    _got=$(knob_hex)
    if [ "$_got" != "$1" ]; then
        fail "$2: knob $_got want $1"
    fi
}

restore_arming() {
    cp "$T/record.good" "$T/lib/sd-env.verified"
    cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
}

reset_good() {
    if ! pf_boot_proof_plant "$T/proof"; then
        fail "proof plant"
    fi
    rm -f "$PF_P1/firstboot/brom-sd-first"
    restore_arming
    export PF_INSTALLER_TEST=1
    export PF_EMMC_BOOT0=uboot
    unset PF_BROM_SD_FIRST || true
    export PF_EMMC_NAME=mmcblk2
    export PF_SD_NAME=mmcblk0
    export PF_EMMC_NODE=$T/node
    export PF_EMMC_DEV=$T/node
    mkdir -p "$PF_SYSFS/block/mmcblk2"
    KNOB=$PF_SYSFS/block/mmcblk2/pf1007_release
    printf 'ro\n' > "$KNOB"
    : > "$PF_LOG"
}

expect_closed() {
    _name=$1
    _before=$(knob_hex)
    if ( pf_emmc_rw_release ); then
        fail "$_name: release returned 0"
    fi
    _after=$(knob_hex)
    if [ "$_before" != "$_after" ]; then
        fail "$_name: knob changed ($_before -> $_after)"
    fi
    if [ "$_after" != "726f0a" ]; then
        fail "$_name: knob is not ro"
    fi
    printf '%s\n' "ok $_name"
}

if ! command -v pf_emmc_rw_release >/dev/null 2>&1; then
    fail "pf_emmc_rw_release is not defined"
fi

# Node identity fails, and every other check would pass. Test mode's
# user path accepts the regular file. The real prod-node check does not.
reset_good
expect_closed "node mismatch"

# Later cases need the name check to pass on a regular-file stand-in.
pf_emmc_prod_node_ok() {
    return 0
}

reset_good
rm -f "$T/lib/sd-env.verified"
expect_closed "missing record"
restore_arming

reset_good
printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
    > "$T/lib/boot0.sha256"
expect_closed "bad pin"
restore_arming

reset_good
printf '%s\n' "loglevel=4 pf_firstboot=auto pf_uboot_script=mmc:0" > "$PF_PROC/cmdline"
expect_closed "FEL no bootdev"

reset_good
if ! pf_boot_proof_plant "$T/proof" 1 mmc:0; then
    fail "plant bootdev 1"
fi
rm -f "$PF_P1/firstboot/brom-sd-first"
export PF_EMMC_NAME=mmcblk2
export PF_SD_NAME=mmcblk0
export PF_EMMC_NODE=$T/node
export PF_EMMC_DEV=$T/node
mkdir -p "$PF_SYSFS/block/mmcblk2"
KNOB=$PF_SYSFS/block/mmcblk2/pf1007_release
printf 'ro\n' > "$KNOB"
expect_closed "eMMC bootdev 1"

reset_good
printf '%s\n' "/dev/mmcblk9p1 $PF_P1 ext4 rw 0 0" > "$PF_PROC/mounts"
expect_closed "failed proof"

reset_good
export PF_EMMC_DEV=$T/other
expect_closed "node path mismatch"
export PF_EMMC_DEV=$T/node

# Store wrote the release word, and the show path did not become rw.
reset_good
if ( pf_emmc_rw_release ); then
    fail "readback: release returned 0"
fi
want_hex "72656c656173650a" "readback"
printf '%s\n' "ok readback not rw"

# Same boot, already rw: no second store.
reset_good
printf 'rw\n' > "$KNOB"
if ! pf_emmc_rw_release; then
    fail "already rw returned nonzero"
fi
want_hex "72770a" "already rw"
printf '%s\n' "ok already rw"

# Kernel show: a store of release is rw afterwards.
pf_emmc_rw_knob_token() {
    _kt=$1
    _khex=$(od -An -tx1 "$_kt" | tr -d ' \n\t' | tr 'A-F' 'a-f')
    case $_khex in
        72770a|7277)
            printf '%s\n' rw
            ;;
        72656c656173650a)
            printf '%s\n' release >> "$PAYLOADS"
            printf 'knob\n' >> "$ORDER"
            printf 'rw\n' > "$_kt"
            printf '%s\n' rw
            ;;
        *)
            printf '%s\n' other
            ;;
    esac
}

reset_good
: > "$PAYLOADS"
: > "$ORDER"
if ! pf_emmc_rw_release; then
    fail "success returned nonzero"
fi
want_hex "72770a" "success"
if [ "$(cat "$PAYLOADS")" != "release" ]; then
    fail "success payload $(cat "$PAYLOADS")"
fi
if ! pf_emmc_rw_release; then
    fail "second release returned nonzero"
fi
if [ "$(cat "$PAYLOADS")" != "release" ]; then
    fail "second release wrote again: $(cat "$PAYLOADS")"
fi
want_hex "72770a" "second release"
printf '%s\n' "ok success once"

# Production write path: knob store after the user path, before dd.
pf_path_is_block() {
    [ "$1" = "$T/node" ]
}
pf_emmc_user_rdev() {
    if [ "$1" != "$T/node" ]; then
        return 1
    fi
    printf '179:16\n'
}
pf_emmc_dd_once() {
    printf 'dd\n' >> "$ORDER"
    return 0
}

reset_good
unset PF_INSTALLER_TEST || true
export PF_EMMC_DEV=$T/node
export PF_EMMC_NAME=mmcblk2
: > "$ORDER"
: > "$PAYLOADS"
if ! pf_emmc_dd_user if="$T/node" bs=1; then
    fail "production dd_user returned nonzero"
fi
if [ "$(cat "$ORDER")" != "knob
dd" ]; then
    fail "order $(cat "$ORDER")"
fi
if [ "$(cat "$PAYLOADS")" != "release" ]; then
    fail "production payload $(cat "$PAYLOADS")"
fi
want_hex "72770a" "production knob"
# Same boot again: another user-area write must not store release again.
: > "$ORDER"
if ! pf_emmc_dd_user if="$T/node" bs=1; then
    fail "second dd_user returned nonzero"
fi
if [ "$(cat "$ORDER")" != "dd" ]; then
    fail "second order $(cat "$ORDER")"
fi
if [ "$(cat "$PAYLOADS")" != "release" ]; then
    fail "second dd rewrote the knob"
fi
printf '%s\n' "ok order before write"

# A failed user path must not store, and must not write the user area.
reset_good
unset PF_INSTALLER_TEST || true
export PF_EMMC_DEV=$T/other
export PF_EMMC_NODE=$T/node
: > "$ORDER"
: > "$PAYLOADS"
if pf_emmc_dd_user if="$T/node" bs=1; then
    fail "mismatched node dd_user returned 0"
fi
if [ -s "$ORDER" ] || [ -s "$PAYLOADS" ]; then
    fail "mismatched node touched knob or dd"
fi
want_hex "726f0a" "mismatched node knob"
printf '%s\n' "ok closed before write"

printf '%s\n' "test_emmc_rw_release ok"
