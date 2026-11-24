#!/bin/sh
# Release pin for install/boot0.sha256. A self-hash of the local binary is
# not a pin: a swapped u-boot-emmc.bin must be refused before any user-area
# write. A matching pin still stages.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build() { :; }
trap installer_cleanup EXIT

stage_rc() {
    emmc_source
    set +e
    ( pf_emmc_stage ) >"$T/stage.out" 2>"$T/stage.err"
    _rc=$?
    set -e
    printf '%s\n' "$_rc"
}

expect_pin_refuse() {
    _name=$1
    _sha=$(emmc_sha_now)
    _rc=$(stage_rc)
    if [ "$_rc" -eq 0 ]; then
        emmc_fail "$_name stage returned 0"
    fi
    if [ "$(emmc_sha_now)" != "$_sha" ]; then
        emmc_fail "$_name wrote the user image"
    fi
    if [ -f "$T/p1/install/boot0.bin" ] || [ -f "$T/p1/install/boot0.sha256" ]; then
        emmc_fail "$_name staged boot0"
    fi
    if ! grep -q 'E-20' "$PF_LOG" "$T/stage.err" "$T/stage.out"; then
        emmc_fail "$_name missing E-20"
    fi
    printf '%s\n' "ok $_name"
}

# Mismatched pin. 32 bytes that are not sha256(u-boot-emmc.bin).
emmc_prepare
dd if=/dev/zero of="$T/p1/boot0.sha256" bs=1 count=32 status=none
expect_pin_refuse "mismatch pin"

# Pin shorter than a raw SHA-256.
emmc_prepare
dd if=/dev/zero of="$T/p1/boot0.sha256" bs=1 count=31 status=none
expect_pin_refuse "short pin"

# No pin file at all.
emmc_prepare
rm -f "$T/p1/boot0.sha256"
expect_pin_refuse "missing pin"

# Pin was right, then the binary changed.
emmc_prepare
python3 -c 'import hashlib, sys
open(sys.argv[2], "wb").write(hashlib.sha256(open(sys.argv[1], "rb").read()).digest())
' "$T/p1/u-boot-emmc.bin" "$T/p1/boot0.sha256"
printf 'X' | dd of="$T/p1/u-boot-emmc.bin" bs=1 seek=32 conv=notrunc status=none
expect_pin_refuse "mutated binary"

# Matching pin still stages. The staged digest is the release pin, not a
# new hash of whatever bytes were copied.
emmc_prepare
"$ROOT/image/pin-boot0.sh" "$T/p1/u-boot-emmc.bin" "$T/p1/boot0.sha256"
_sha=$(emmc_sha_now)
_rc=$(stage_rc)
if [ "$_rc" -ne 0 ]; then
    emmc_fail "good pin stage failed"
fi
if [ "$(emmc_sha_now)" != "$_sha" ]; then
    emmc_fail "good pin wrote the user image"
fi
cmp -s "$T/p1/boot0.sha256" "$T/p1/install/boot0.sha256" \
    || emmc_fail "staged boot0.sha256 is not the release pin"
cmp -s "$T/p1/u-boot-emmc.bin" "$T/p1/install/boot0.bin" \
    || emmc_fail "staged boot0.bin"
python3 -c 'import hashlib, sys
digest = hashlib.sha256(open(sys.argv[1], "rb").read()).digest()
got = open(sys.argv[2], "rb").read()
if got != digest or len(got) != 32:
    sys.exit("boot0.sha256")
' "$T/p1/install/boot0.bin" "$T/p1/install/boot0.sha256" \
    || emmc_fail "staged pin does not match boot0.bin"
printf '%s\n' "ok good pin"
echo "test_boot0_pin ok"
