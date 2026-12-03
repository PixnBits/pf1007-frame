#!/bin/sh
# Production user-path allow: armed + proof + identified block node.
# The staged record and pin are fixtures. Dropping the record or changing
# the pin leaves the path unarmed. Tests use regular files, stubs, and
# /dev/null (stat only). No real eMMC.
set -eu
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"

fail() {
    printf '%s\n' "test_emmc_prod_gate: $*" >&2
    if [ -f "$PF_LOG" ]; then
        cat "$PF_LOG" >&2
    fi
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-prod-gate.XXXXXX")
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

PF_LOG=$T/gate.log
PF_SCREEN=$T/screen.txt
PF_P1=$T/p1
PF_P4=$T/p4
export PF_LOG PF_SCREEN PF_P1 PF_P4
: > "$PF_LOG"
: > "$PF_SCREEN"
mkdir -p "$PF_P1/firstboot" "$PF_P4" "$T/lib/installer/lib"
printf 'PF_EMMC_BOOT0=uboot\n' > "$PF_P1/BUILDINFO"

write_record() {
    {
        printf 'name=uboot.env\n'
        printf 'size=65536\n'
        printf 'crc=ok\n'
        printf 'measured_by=owner\n'
    } > "$1"
}

cp "$ROOT/image/installer/lib/sd-fw_env.config" "$T/lib/installer/lib/sd-fw_env.config"
cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
write_record "$T/lib/sd-env.verified"
export PF_LIB="$T/lib/installer/lib"

unset PF_INSTALLER_TEST || true
unset PF_SD_ENV_VERIFIED || true
unset PF_BOOT0_ARM_PIN || true
unset PF_BOOT0_PIN || true
unset PF_BROM_SD_FIRST || true
export PF_EMMC_BOOT0=uboot
export PF_EMMC_NAME=mmcblk2
export PF_SD_NAME=mmcblk0
export PF_EMMC_DEV=/dev/mmcblk2

if ! pf_emmc_arming_allowed; then
    fail "staged fixture did not arm (predicate missing or pin/record not both required yet)"
fi

printf 'plain\n' > "$T/node"
printf 'target\n' > "$T/linktgt"
ln -s "$T/linktgt" "$T/link"

expect_refuse() {
    _er_name=$1
    _er_msg=${2:-}
    : > "$PF_LOG"
    if pf_emmc_user_path >/dev/null 2>"$T/path.err"; then
        fail "$_er_name: accepted ${PF_EMMC_DEV:-}"
    fi
    if [ -n "$_er_msg" ]; then
        if ! grep -q "$_er_msg" "$PF_LOG"; then
            fail "$_er_name: log missing: $_er_msg"
        fi
    fi
    printf '%s\n' "ok $_er_name"
}

# Unarmed: drop the record.
mv "$T/lib/sd-env.verified" "$T/lib/sd-env.verified.off"
export PF_EMMC_DEV=$T/node
expect_refuse "unarmed" "not armed"
mv "$T/lib/sd-env.verified.off" "$T/lib/sd-env.verified"

# Pin mismatch with the record present stays closed.
printf '%s\n' "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
    > "$T/lib/boot0.sha256"
export PF_EMMC_DEV=$T/node
expect_refuse "altered pin" "not armed"
cp "$ROOT/image/uboot/boot0.sha256" "$T/lib/boot0.sha256"
if ! pf_emmc_arming_allowed; then
    fail "restored pin did not arm"
fi

# Production must not read the host proc or sysfs.
if ! pf_boot_proof_none "$T/proof"; then
    fail "proof none"
fi

# Armed, no runtime proof, mode uboot.
rm -f "$PF_P1/firstboot/brom-sd-first"
export PF_EMMC_BOOT0=uboot
unset PF_BROM_SD_FIRST || true
export PF_EMMC_DEV=$T/node
expect_refuse "armed no-proof uboot" "no proof"

# PF_BROM_SD_FIRST=1 env alone does not count in production.
export PF_BROM_SD_FIRST=1
expect_refuse "brom env alone" "no proof"
unset PF_BROM_SD_FIRST || true

# A pre-existing marker is not proof.
printf 'sd-before-emmc\n' > "$PF_P1/firstboot/brom-sd-first"
expect_refuse "marker alone" "no proof"
rm -f "$PF_P1/firstboot/brom-sd-first"

# Armed + runtime proof, but the node is not a production block device.
if ! pf_boot_proof_plant "$T/proof"; then
    fail "proof plant"
fi
rm -f "$PF_P1/firstboot/brom-sd-first"

export PF_EMMC_DEV=$T/node
export PF_EMMC_NAME=mmcblk2
expect_refuse "regular file"

export PF_EMMC_DEV=$T/link
expect_refuse "symlink"

# /dev/null: stat only, character device. Name is a mismatch vs mmcblk2.
export PF_EMMC_DEV=/dev/null
export PF_EMMC_NAME=mmcblk2
expect_refuse "/dev/null"

# Name mismatch vs /dev/$PF_EMMC_NAME
export PF_EMMC_DEV=$T/node
export PF_EMMC_NAME=mmcblk2
expect_refuse "name mismatch"

export PF_EMMC_DEV=/dev/mmcblk2boot0
export PF_EMMC_NAME=mmcblk2boot0
expect_refuse "boot0 name"

export PF_EMMC_DEV=/dev/mmcblk2rpmb
export PF_EMMC_NAME=mmcblk2rpmb
expect_refuse "rpmb name"

export PF_EMMC_DEV=/dev/mmcblk2p1
export PF_EMMC_NAME=mmcblk2p1
expect_refuse "partition name"

# Restore a production-looking name. Stub block + rdev so a regular file
# can show the bind export and that dd_once passes rdev=. Never a real device.
export PF_EMMC_NAME=mmcblk2
export PF_SD_NAME=mmcblk0
export PF_EMMC_DEV=$T/node
export PF_EMMC_BOOT0=uboot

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
unset PF_INSTALLER_TEST || true
# Command substitution drops bind exports. Run the gate in this shell.
if ! pf_emmc_user_path >/dev/null; then
    fail "stubbed production node refused"
fi
if [ "${PF_EMMC_BIND_PATH:-}" != "$T/node" ]; then
    fail "PF_EMMC_BIND_PATH ${PF_EMMC_BIND_PATH:-}"
fi
if [ -z "${PF_EMMC_BIND_DEV:-}" ] || [ -z "${PF_EMMC_BIND_INO:-}" ]; then
    fail "missing bind dev/ino"
fi
if [ "${PF_EMMC_BIND_RDEV:-}" != "179:16" ]; then
    fail "PF_EMMC_BIND_RDEV ${PF_EMMC_BIND_RDEV:-}"
fi
printf '%s\n' "ok bind exports PF_EMMC_BIND_RDEV"

cat > "$T/fake-ofd" << 'EOF'
#!/bin/sh
printf '%s\n' "$@" > "${PF_OFD_ARGV:?}"
exit 0
EOF
chmod 755 "$T/fake-ofd"
export PF_OFD_ARGV=$T/ofd.argv
: > "$PF_OFD_ARGV"

pf_emmc_ofd_bin() {
    printf '%s\n' "$T/fake-ofd"
}

_dev=$PF_EMMC_BIND_DEV
_ino=$PF_EMMC_BIND_INO
printf 'IN\n' > "$T/in"
if ! pf_emmc_dd_once "$T/node" "$_dev" "$_ino" if="$T/in" bs=1; then
    fail "dd_once with bind rdev returned nonzero"
fi
if ! grep -F -q "rdev=179:16" "$PF_OFD_ARGV"; then
    cat "$PF_OFD_ARGV" >&2
    fail "dd_once did not pass rdev="
fi
if ! grep -F -q "dev=$_dev" "$PF_OFD_ARGV"; then
    fail "dd_once dropped dev="
fi
if ! grep -F -q "ino=$_ino" "$PF_OFD_ARGV"; then
    fail "dd_once dropped ino="
fi
printf '%s\n' "ok dd_once passes rdev="

# Mutant killers: later checks already pass, so dropping one check accepts.
mv "$T/lib/sd-env.verified" "$T/lib/sd-env.verified.off"
expect_refuse "unarmed with stubs" "not armed"
mv "$T/lib/sd-env.verified.off" "$T/lib/sd-env.verified"

# Drop the runtime evidence. A marker must not satisfy the proof.
if ! pf_boot_proof_none "$T/proof"; then
    fail "proof none for killers"
fi
rm -f "$PF_P1/firstboot/brom-sd-first"
expect_refuse "no proof with stubs" "no proof"

export PF_BROM_SD_FIRST=1
expect_refuse "brom env with stubs" "no proof"
unset PF_BROM_SD_FIRST || true

# Name and block killers must already be past the proof.
if ! pf_boot_proof_plant "$T/proof"; then
    fail "proof plant for name"
fi
rm -f "$PF_P1/firstboot/brom-sd-first"

# skip-name: real name check, block+rdev stubs, regular-file stand-in.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
pf_path_is_block() {
    [ "$1" = "$T/node" ]
}
pf_emmc_user_rdev() {
    if [ "$1" != "$T/node" ]; then
        return 1
    fi
    printf '179:16\n'
}
export PF_EMMC_DEV=$T/node
export PF_EMMC_NAME=mmcblk2
export PF_SD_NAME=mmcblk0
expect_refuse "name mismatch with block+rdev stubs"

# accept-nonblock: name override + rdev stub, real block check.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
pf_emmc_prod_node_ok() {
    [ "$PF_EMMC_DEV" = "$T/node" ] && [ "$PF_EMMC_NAME" = mmcblk2 ]
}
pf_emmc_user_rdev() {
    if [ "$1" != "$T/node" ]; then
        return 1
    fi
    printf '179:16\n'
}
export PF_EMMC_DEV=$T/node
export PF_EMMC_NAME=mmcblk2
expect_refuse "nonblock with name+rdev stubs"

# Test-mode branch clears PF_EMMC_BIND_RDEV. Restore real helpers first.
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"
export PF_INSTALLER_TEST=1
export PF_EMMC_NODE=$T/node
export PF_EMMC_DEV=$T/node
export PF_EMMC_BIND_RDEV=179:16
: > "$PF_LOG"
if ! pf_emmc_user_path >/dev/null; then
    fail "test mode refused a regular file"
fi
if [ "${PF_EMMC_BIND_PATH:-}" != "$T/node" ]; then
    fail "test path ${PF_EMMC_BIND_PATH:-}"
fi
if [ -n "${PF_EMMC_BIND_RDEV:-}" ]; then
    fail "test branch left PF_EMMC_BIND_RDEV=${PF_EMMC_BIND_RDEV}"
fi
printf '%s\n' "ok test branch clears PF_EMMC_BIND_RDEV"

echo "test_emmc_prod_gate ok"
