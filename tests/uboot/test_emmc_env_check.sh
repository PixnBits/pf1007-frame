#!/bin/sh
# Mutation tests for image/uboot/check-emmc-env.sh. No docker, no network,
# no block device. mktemp under ${TMPDIR:-/tmp}.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CHECK=$ROOT/image/uboot/check-emmc-env.sh
BOOT=$(cat "$ROOT/image/uboot/emmc-bootcmd.txt")
if [ -z "$BOOT" ]; then
    printf '%s\n' "test_emmc_env_check: emmc-bootcmd.txt is empty" >&2
    exit 1
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-env.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_emmc_env_check: $*" >&2
    exit 1
}

# Header lines name fel/pxe/dhcp and distro_bootcmd. The checker must
# look at bootcmd only. A whole-file scan would reject this file.
write_env() {
    _boot=$1
    _out=$2
    _extra=$3
    {
        printf '%s\n' 'scriptaddr=0x43100000'
        printf '%s\n' 'boot_targets=fel mmc_auto '
        printf '%s\n' "distro_bootcmd=for target in \${boot_targets}; do run bootcmd_\${target}; done"
        printf '%s\n' 'bootcmd_mmc0=devnum=0; run mmc_boot'
        if [ -n "$_boot" ]; then
            printf 'bootcmd=%s\n' "$_boot"
        fi
        if [ -n "$_extra" ]; then
            printf '%s\n' "$_extra"
        fi
    } > "$_out"
}

write_env "$BOOT" "$T/good.env" ""
if ! "$CHECK" "$T/good.env" >"$T/good.out" 2>"$T/good.err"; then
    cat "$T/good.err" >&2
    fail "known-good env was rejected"
fi

caught=0
total=0
survived=

run_mut() {
    _name=$1
    _file=$2
    total=$((total + 1))
    set +e
    "$CHECK" "$_file" >"$T/mut.out" 2>"$T/mut.err"
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        survived="$survived $_name"
        printf '%s\n' "SURVIVED $_name" >&2
        cat "$T/mut.out" >&2
        return 0
    fi
    caught=$((caught + 1))
}

write_env "run distro_bootcmd" "$T/mut.env" ""
run_mut "bootcmd=run distro_bootcmd" "$T/mut.env"
write_env "" "$T/mut.env" ""
run_mut "missing bootcmd line" "$T/mut.env"
write_env "$(printf '%s' "$BOOT" | sed 's/mmc 1:1/mmc 0:1/')" "$T/mut.env" ""
run_mut "bootcmd mmc 0" "$T/mut.env"
write_env "${BOOT}; mmc dev mmc0" "$T/mut.env" ""
run_mut "bootcmd mmc0" "$T/mut.env"
write_env "${BOOT}; usb start" "$T/mut.env" ""
run_mut "bootcmd usb" "$T/mut.env"
write_env "${BOOT}; pxe get" "$T/mut.env" ""
run_mut "bootcmd pxe" "$T/mut.env"
write_env "${BOOT}; dhcp" "$T/mut.env" ""
run_mut "bootcmd dhcp" "$T/mut.env"
write_env "${BOOT}; fel" "$T/mut.env" ""
run_mut "bootcmd fel" "$T/mut.env"
write_env "${BOOT}; run bootcmd_mmc0" "$T/mut.env" ""
run_mut "bootcmd run bootcmd_mmc0" "$T/mut.env"
write_env "${BOOT} || run distro_bootcmd" "$T/mut.env" ""
run_mut "bootcmd || run distro_bootcmd" "$T/mut.env"
write_env "${BOOT%?}]" "$T/mut.env" ""
run_mut "bootcmd one-character change" "$T/mut.env"
# A later bootcmd= wins in U-Boot (lib/hashtable.c ENV_ENTER).
write_env "$BOOT" "$T/mut.env" "bootcmd=echo override"
run_mut "duplicate bootcmd line" "$T/mut.env"
write_env "$BOOT" "$T/mut.env" "preboot=usb start"
run_mut "preboot line" "$T/mut.env"

write_env "$BOOT" "$T/mut.env" ""
sed -i 's/^boot_targets=.*/boot_targets=fel mmc_auto pxe dhcp /' "$T/mut.env"
run_mut "boot_targets pxe dhcp" "$T/mut.env"
write_env "$BOOT" "$T/mut.env" ""
sed -i 's/^boot_targets=.*/boot_targets=usb /' "$T/mut.env"
run_mut "boot_targets usb" "$T/mut.env"
write_env "$BOOT" "$T/mut.env" ""
sed -i 's/^boot_targets=.*/boot_targets=sd /' "$T/mut.env"
run_mut "boot_targets sd" "$T/mut.env"
write_env "$BOOT" "$T/mut.env" ""
sed -i 's/^boot_targets=.*/boot_targets=tftp /' "$T/mut.env"
run_mut "boot_targets tftp" "$T/mut.env"
write_env "$BOOT" "$T/mut.env" ""
sed -i 's/^boot_targets=.*/boot_targets=fel dhcp /' "$T/mut.env"
run_mut "boot_targets dhcp" "$T/mut.env"
write_env "$BOOT" "$T/mut.env" ""
grep -v '^boot_targets=' "$T/mut.env" > "$T/mut2.env"
mv "$T/mut2.env" "$T/mut.env"
run_mut "missing boot_targets" "$T/mut.env"

printf 'emmc env mutations: %s/%s caught\n' "$caught" "$total"
if [ -n "$survived" ]; then
    fail "mutations survived:$survived"
fi
if [ "$caught" -ne "$total" ] || [ "$total" -eq 0 ]; then
    fail "caught $caught of $total"
fi
echo "test_emmc_env_check ok"
