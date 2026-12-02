#!/bin/sh
# Arming is record AND pin. Production ignores test overrides.
# This test never calls the one-shot request or store.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
fail() {
    printf '%s\n' "test_arming_requires_record_and_pin: $*" >&2
    exit 1
}

PIN_HEX=5ec2cdd96ca54378f55a161a6a59626de926ee8dcec18c565162c4b8490a3f6b
OTHER_HEX=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa

T=$(mktemp -d "${TMPDIR:-/tmp}/arming-record-pin.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

export PF_LOG="$T/log"
export PF_SCREEN="$T/screen"
: > "$PF_LOG"
: > "$PF_SCREEN"
mkdir -p "$T/p1/firstboot" "$T/p4"
export PF_P1="$T/p1"
export PF_P4="$T/p4"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

if ! grep -F -q "PF_EMMC_ARM_BOOT0_SHA256=$PIN_HEX" \
    "$ROOT/image/installer/lib/emmc-write.sh"
then
    fail "constant missing or not equal to the committed pin"
fi
_file_pin=$(tr -d ' \n\r\t' < "$ROOT/image/uboot/boot0.sha256")
if [ "$_file_pin" != "$PIN_HEX" ]; then
    fail "image/uboot/boot0.sha256 is not the expected pin"
fi
if ! grep -F -q "$PIN_HEX" "$ROOT/image/uboot/BOOT0-PIN.md"; then
    fail "BOOT0-PIN.md does not contain the expected pin"
fi
printf '%s\n' "ok constant matches boot0.sha256 and BOOT0-PIN.md"

_committed=$ROOT/image/installer/lib/sd-env.verified
if [ -L "$_committed" ]; then
    fail "committed record is a symlink"
fi
if [ ! -f "$_committed" ]; then
    fail "committed record is not a regular file"
fi
{
    printf 'name=uboot.env\n'
    printf 'size=65536\n'
    printf 'crc=ok\n'
    printf 'measured_by=owner\n'
} > "$T/four"
if ! cmp -s "$_committed" "$T/four"; then
    fail "committed record is not the four-line form"
fi
printf '%s\n' "ok committed record is the four-line form"

write_record() {
    _dest=$1
    {
        printf 'name=uboot.env\n'
        printf 'size=65536\n'
        printf 'crc=ok\n'
        printf 'measured_by=owner\n'
    } > "$_dest"
}

stage_lib() {
    _base=$1
    mkdir -p "$_base/installer/lib"
    cp "$ROOT/image/installer/lib/sd-fw_env.config" \
        "$_base/installer/lib/sd-fw_env.config"
}

expect_arm() {
    _ea_name=$1
    _ea_want=$2
    set +e
    pf_emmc_arming_allowed
    _ea_rc=$?
    set -e
    if [ "$_ea_want" = 1 ]; then
        if [ "$_ea_rc" -ne 0 ]; then
            fail "$_ea_name: arming false, want true"
        fi
    else
        if [ "$_ea_rc" -eq 0 ]; then
            fail "$_ea_name: arming true, want false"
        fi
    fi
    printf '%s\n' "ok $_ea_name"
}

# (i) no record + real pin -> false. Production mode.
# Fixture only. The committed record is not copied into this stage.
stage_lib "$T/i"
cp "$ROOT/image/uboot/boot0.sha256" "$T/i/boot0.sha256"
export PF_LIB="$T/i/installer/lib"
unset PF_INSTALLER_TEST || true
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true
expect_arm "i no-record real-pin" 0

# (ii) valid fixture record + real tree pin copy -> true
stage_lib "$T/ii"
cp "$ROOT/image/uboot/boot0.sha256" "$T/ii/boot0.sha256"
write_record "$T/ii/sd-env.verified"
export PF_LIB="$T/ii/installer/lib"
unset PF_INSTALLER_TEST || true
expect_arm "ii record+pin" 1

# (iii) valid record + different valid hash -> false
stage_lib "$T/iii"
printf '%s\n' "$OTHER_HEX" > "$T/iii/boot0.sha256"
write_record "$T/iii/sd-env.verified"
export PF_LIB="$T/iii/installer/lib"
expect_arm "iii other hash" 0

# (iv) valid record + pin symlink -> false
stage_lib "$T/iv"
cp "$ROOT/image/uboot/boot0.sha256" "$T/iv/boot0.real"
ln -s "$T/iv/boot0.real" "$T/iv/boot0.sha256"
write_record "$T/iv/sd-env.verified"
export PF_LIB="$T/iv/installer/lib"
expect_arm "iv pin symlink" 0

# (v) production ignores PF_BOOT0_ARM_PIN and PF_SD_ENV_VERIFIED
stage_lib "$T/v"
printf '%s\n' "$OTHER_HEX" > "$T/v/boot0.sha256"
write_record "$T/v/ok.rec"
write_record "$T/v/sd-env.verified"
export PF_LIB="$T/v/installer/lib"
export PF_BOOT0_ARM_PIN=$OTHER_HEX
export PF_SD_ENV_VERIFIED="$T/v/ok.rec"
unset PF_INSTALLER_TEST || true
expect_arm "v prod ignores ARM_PIN (wrong file, override matches file)" 0
rm -f "$T/v/sd-env.verified"
cp "$ROOT/image/uboot/boot0.sha256" "$T/v/boot0.sha256"
export PF_BOOT0_ARM_PIN=$OTHER_HEX
export PF_SD_ENV_VERIFIED="$T/v/ok.rec"
expect_arm "v prod ignores SD_ENV_VERIFIED (no production record)" 0
write_record "$T/v/sd-env.verified"
export PF_BOOT0_ARM_PIN=$OTHER_HEX
expect_arm "v prod ignores ARM_PIN (good file, other override)" 1
unset PF_BOOT0_ARM_PIN || true
unset PF_SD_ENV_VERIFIED || true

# (vi) test mode honours PF_BOOT0_ARM_PIN
stage_lib "$T/vi"
printf '%s\n' "$OTHER_HEX" > "$T/vi/boot0.sha256"
write_record "$T/vi/sd-env.verified"
export PF_LIB="$T/vi/installer/lib"
export PF_INSTALLER_TEST=1
unset PF_BOOT0_ARM_PIN || true
expect_arm "vi test without override, other pin" 0
export PF_BOOT0_ARM_PIN=$OTHER_HEX
expect_arm "vi test honours ARM_PIN" 1
unset PF_INSTALLER_TEST || true
unset PF_BOOT0_ARM_PIN || true

# (vii) committed record bytes + real pin -> true. Delete the record ->
# false. Restore the record and alter the pin -> false.
stage_lib "$T/vii"
cp "$ROOT/image/uboot/boot0.sha256" "$T/vii/boot0.sha256"
cp "$ROOT/image/installer/lib/sd-env.verified" "$T/vii/sd-env.verified"
export PF_LIB="$T/vii/installer/lib"
unset PF_INSTALLER_TEST || true
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true
expect_arm "vii committed record+pin" 1
rm -f "$T/vii/sd-env.verified"
expect_arm "vii record deleted" 0
cp "$ROOT/image/installer/lib/sd-env.verified" "$T/vii/sd-env.verified"
printf '%s\n' "$OTHER_HEX" > "$T/vii/boot0.sha256"
expect_arm "vii pin altered" 0

echo "test_arming_requires_record_and_pin ok"
