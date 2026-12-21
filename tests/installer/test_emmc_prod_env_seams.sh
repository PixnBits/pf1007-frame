#!/bin/sh
# Production reads the packed boot-partition mode and the shipped env
# config, and it resolves the installer root from the script path.
# Test mode still honors the environment. Nothing here opens a device
# or sets the one-shot boot0 flag.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"

fail() {
    printf '%s\n' "test_emmc_prod_env_seams: $*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        cat "$PF_LOG" >&2 || true
    fi
    exit 1
}

canon() {
    CDPATH= cd -- "$1" && pwd
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-prod-seams.XXXXXX")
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

PF_LOG=$T/seams.log
PF_SCREEN=$T/screen.txt
PF_P1=$T/p1
PF_P4=$T/p4
export PF_LOG PF_SCREEN PF_P1 PF_P4
mkdir -p "$PF_P1/firstboot" "$PF_P4" "$T/lib/installer/lib" "$T/proc"
: > "$PF_LOG"
: > "$PF_SCREEN"
printf 'loglevel=4\n' > "$T/proc/cmdline"
export PF_PROC=$T/proc

{
    printf 'name=uboot.env\n'
    printf 'size=65536\n'
    printf 'crc=ok\n'
    printf 'measured_by=owner\n'
} > "$T/lib/sd-env.verified"
cp "$ROOT/image/installer/lib/sd-fw_env.config" "$T/lib/installer/lib/sd-fw_env.config"
cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
export PF_LIB=$T/lib/installer/lib

# No packed file is reachable from this PF_LIB, so production is uboot.
# The boot-partition copy and PF_BUILDINFO both say skip and are ignored.
printf 'PF_EMMC_BOOT0=skip\n' > "$PF_P1/BUILDINFO"
printf 'PF_EMMC_BOOT0=skip\n' > "$T/skip-buildinfo"
export PF_BUILDINFO=$T/skip-buildinfo
export PF_EMMC_BOOT0=skip
unset PF_INSTALLER_TEST || true
unset PF_BROM_SD_FIRST || true
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true

if ! pf_emmc_arming_allowed; then
    fail "staged fixture did not arm"
fi

_mode=$(pf_emmc_mode) || fail "production mode failed"
if [ "$_mode" != uboot ]; then
    fail "production mode is ${_mode}, want uboot from packed buildinfo"
fi
if [ "${PF_EMMC_BOOT0:-}" != skip ]; then
    fail "production mode overwrote PF_EMMC_BOOT0"
fi
: > "$PF_LOG"
if pf_emmc_user_path >/dev/null 2>"$T/path.err"; then
    fail "production skip env accepted the user path"
fi
if ! grep -F -q "no proof" "$PF_LOG"; then
    fail "production skip env did not require the proof"
fi
printf '%s\n' "ok production ignores PF_EMMC_BOOT0 and PF_BUILDINFO and boot-partition BUILDINFO"

# Production reads the packed /etc/pf1007-build under the root that holds
# the fixed installer path.
_lib_save=$PF_LIB
R=$T/root
mkdir -p "$R/usr/lib/pf1007/installer/lib" "$R/etc"
PF_LIB=$R/usr/lib/pf1007/installer/lib
printf 'PF_EMMC_BOOT0=skip\n' > "$R/etc/pf1007-build"
_mode=$(pf_emmc_mode) || fail "packed skip mode failed"
if [ "$_mode" != skip ]; then
    fail "production ignored packed skip (got ${_mode})"
fi
printf 'PF_EMMC_BOOT0=uboot\n' > "$R/etc/pf1007-build"
_mode=$(pf_emmc_mode) || fail "packed uboot mode failed"
if [ "$_mode" != uboot ]; then
    fail "packed uboot read as ${_mode}"
fi
printf 'PF_EMMC_BOOT0=linux\n' > "$R/etc/pf1007-build"
if pf_emmc_mode >/dev/null 2>&1; then
    fail "packed bad mode accepted"
fi
rm -f "$R/etc/pf1007-build"
printf 'PF_EMMC_BOOT0=skip\n' > "$T/link-target"
ln -s "$T/link-target" "$R/etc/pf1007-build"
_mode=$(pf_emmc_mode) || fail "packed symlink mode failed"
if [ "$_mode" != uboot ]; then
    fail "packed symlink was followed (got ${_mode})"
fi
rm -f "$R/etc/pf1007-build"
_mode=$(pf_emmc_mode) || fail "missing packed mode failed"
if [ "$_mode" != uboot ]; then
    fail "missing packed file read as ${_mode}"
fi
PF_LIB=$_lib_save
printf '%s\n' "ok production reads only packed /etc/pf1007-build"

# A skip file outside the fixed installer path is not production mode.
mkdir -p "$T/odd/lib/etc"
printf 'PF_EMMC_BOOT0=skip\n' > "$T/odd/lib/etc/pf1007-build"
PF_LIB=$T/odd/lib
_mode=$(pf_emmc_mode) || fail "odd lib mode failed"
if [ "$_mode" != uboot ]; then
    fail "odd lib accepted packed skip (got ${_mode})"
fi
mkdir -p "$T/root2/etc"
printf 'PF_EMMC_BOOT0=skip\n' > "$T/root2/etc/pf1007-build"
PF_LIB=$T/root2/usr/lib/pf1007/installer/lib2
_mode=$(pf_emmc_mode) || fail "lib2 mode failed"
if [ "$_mode" != uboot ]; then
    fail "lib2 suffix accepted packed skip (got ${_mode})"
fi
# The fixed tail is the whole /usr/lib/pf1007/installer/lib suffix.
# A shorter installer/lib tail, with its own skip file, is still uboot.
mkdir -p "$T/side/installer/lib/etc"
printf 'PF_EMMC_BOOT0=skip\n' > "$T/side/installer/lib/etc/pf1007-build"
PF_LIB=$T/side/installer/lib
_mode=$(pf_emmc_mode) || fail "short installer lib mode failed"
if [ "$_mode" != uboot ]; then
    fail "short installer lib accepted packed skip (got ${_mode})"
fi
unset PF_LIB
_mode=$(pf_emmc_mode) || fail "unset PF_LIB mode failed"
if [ "$_mode" != uboot ]; then
    fail "unset PF_LIB read as ${_mode}"
fi
export PF_LIB=$_lib_save
printf '%s\n' "ok production ignores packed files outside the fixed path"

export PF_INSTALLER_TEST=1
_mode=$(pf_emmc_mode) || fail "test mode failed"
if [ "$_mode" != skip ]; then
    fail "test mode ignored PF_EMMC_BOOT0=skip (got ${_mode})"
fi
unset PF_INSTALLER_TEST || true
printf '%s\n' "ok test mode still honors PF_EMMC_BOOT0"

printf 'other.env 0x00000 0x20000\n' > "$T/alt.cfg"
export PF_SD_FW_ENV_CONFIG=$T/alt.cfg
unset PF_INSTALLER_TEST || true
_cfg=$(pf_emmc_boot0_env_cfg) || fail "production env cfg failed"
if [ "$_cfg" != "$PF_LIB/sd-fw_env.config" ]; then
    fail "production honored PF_SD_FW_ENV_CONFIG (${_cfg})"
fi
export PF_INSTALLER_TEST=1
_cfg=$(pf_emmc_boot0_env_cfg) || fail "test env cfg failed"
if [ "$_cfg" != "$T/alt.cfg" ]; then
    fail "test mode ignored PF_SD_FW_ENV_CONFIG (${_cfg})"
fi
unset PF_INSTALLER_TEST || true
unset PF_SD_FW_ENV_CONFIG || true
printf '%s\n' "ok env config override is test-only"

mkdir -p "$T/real/lib" "$T/decoy/lib"
awk '
    { print }
    index($0, "PF_LIB=$PF_INSTALLER_ROOT") { seen = 1 }
    seen && $0 == "fi" { exit }
' "$ROOT/image/installer/pf-firstboot.sh" > "$T/real/pf-firstboot.sh"
cat >> "$T/real/pf-firstboot.sh" << 'EOF'
printf '%s\n' "$PF_LIB"
exit 0
EOF
chmod 755 "$T/real/pf-firstboot.sh"

_prod=$(env -u PF_INSTALLER_TEST PF_INSTALLER_ROOT="$T/decoy" \
    sh "$T/real/pf-firstboot.sh") || fail "production root prefix failed"
if [ "$(canon "$_prod")" != "$(canon "$T/real/lib")" ]; then
    fail "production honored PF_INSTALLER_ROOT (${_prod})"
fi
_test=$(PF_INSTALLER_TEST=1 PF_INSTALLER_ROOT="$T/decoy" \
    sh "$T/real/pf-firstboot.sh") || fail "test root prefix failed"
if [ "$(canon "$_test")" != "$(canon "$T/decoy/lib")" ]; then
    fail "test mode ignored PF_INSTALLER_ROOT (${_test})"
fi
printf '%s\n' "ok installer root override is test-only"

printf '%s\n' "test_emmc_prod_env_seams ok"
