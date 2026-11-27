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

# p1 pin matches the binary. The external anchor does not. A same-run
# self-hash of that pair must not stage.
emmc_prepare
dd if=/dev/zero of="$T/boot0.external.pin" bs=1 count=32 status=none
export PF_BOOT0_PIN=$T/boot0.external.pin
expect_pin_refuse "external pin mismatch"

# Binary and p1 pin were swapped together. The external anchor is the
# original digest. Stage must still refuse.
emmc_prepare
cp "$T/boot0.external.pin" "$T/boot0.original.pin"
printf 'X' | dd of="$T/p1/u-boot-emmc.bin" bs=1 seek=32 conv=notrunc status=none
"$ROOT/image/pin-boot0.sh" "$T/p1/u-boot-emmc.bin" "$T/p1/boot0.sha256"
export PF_BOOT0_PIN=$T/boot0.original.pin
expect_pin_refuse "self-pin swapped binary"

# No external pin file at all. p1's own digest is not enough.
emmc_prepare
unset PF_BOOT0_PIN
expect_pin_refuse "no external pin"

# Hex form of the same digest is an external pin too.
emmc_prepare
python3 -c 'import sys
raw = open(sys.argv[1], "rb").read()
open(sys.argv[2], "w").write(raw.hex() + "\n")
' "$T/p1/boot0.sha256" "$T/boot0.external.hex"
export PF_BOOT0_PIN=$T/boot0.external.hex
_sha=$(emmc_sha_now)
_rc=$(stage_rc)
if [ "$_rc" -ne 0 ]; then
    emmc_fail "hex pin stage failed"
fi
if [ "$(emmc_sha_now)" != "$_sha" ]; then
    emmc_fail "hex pin wrote the user image"
fi
cmp -s "$T/p1/boot0.sha256" "$T/p1/install/boot0.sha256" \
    || emmc_fail "hex pin did not stage the raw digest"
printf '%s\n' "ok hex pin"

# Payload must stage from the external pin, not by hashing the binary.
payload_src=$T/payload-src
payload_dest=$T/payload-dest
make_payload() {
    rm -rf "$payload_src" "$payload_dest"
    mkdir -p "$payload_src/firmware"
    printf 'z\n' > "$payload_src/zImage"
    printf 'd\n' > "$payload_src/sun8i-a33-pf1007-emmc.dtb"
    printf 'u\n' > "$payload_src/uInitrd"
    printf 'boot_slot\n' > "$payload_src/boot-emmc.scr"
    printf '0\n' > "$payload_src/VERSION"
    printf 'uboot-fixture\n' > "$payload_src/u-boot-emmc.bin"
    printf 'fw\n' > "$payload_src/firmware/a.bin"
}

run_payload() {
    set +e
    PF_EMMC_PAYLOAD_DIR=$payload_src PF_EMMC_PAYLOAD_OUT=$payload_dest \
        "$ROOT/image/emmc-payload.sh" >"$T/pay.out" 2>"$T/pay.err"
    _prc=$?
    set -e
    printf '%s\n' "$_prc"
}

make_payload
unset PF_BOOT0_PIN
_prc=$(run_payload)
if [ "$_prc" -eq 0 ] || grep -q 'emmc-payload: staged' "$T/pay.out" "$T/pay.err"; then
    emmc_fail "payload staged without an external pin"
fi
printf '%s\n' "ok payload missing pin"

make_payload
dd if=/dev/zero of="$T/payload.wrong.pin" bs=1 count=32 status=none
PF_BOOT0_PIN=$T/payload.wrong.pin
export PF_BOOT0_PIN
_prc=$(run_payload)
if [ "$_prc" -eq 0 ] || grep -q 'emmc-payload: staged' "$T/pay.out" "$T/pay.err"; then
    emmc_fail "payload staged against the wrong external pin"
fi
if [ -f "$payload_dest/boot0.sha256" ]; then
    emmc_fail "payload left a pin after a mismatch"
fi
printf '%s\n' "ok payload wrong pin"

make_payload
"$ROOT/image/pin-boot0.sh" "$payload_src/u-boot-emmc.bin" "$T/payload.good.pin"
PF_BOOT0_PIN=$T/payload.good.pin
export PF_BOOT0_PIN
_prc=$(run_payload)
if [ "$_prc" -ne 0 ]; then
    cat "$T/pay.err" >&2
    emmc_fail "payload rejected a matching external pin"
fi
grep -q 'emmc-payload: staged' "$T/pay.out" || emmc_fail "payload did not stage"
cmp -s "$T/payload.good.pin" "$payload_dest/boot0.sha256" \
    || emmc_fail "payload dest pin is not the external pin"
cmp -s "$T/payload.good.pin" "$payload_src/boot0.sha256" \
    || emmc_fail "payload did not stage p1/boot0.sha256 from the external pin"
python3 -c 'import hashlib, sys
pin = open(sys.argv[1], "rb").read()
digest = hashlib.sha256(open(sys.argv[2], "rb").read()).digest()
if pin != digest or len(pin) != 32:
    sys.exit(1)
' "$payload_dest/boot0.sha256" "$payload_dest/u-boot-emmc.bin" \
    || emmc_fail "staged payload pin does not match the binary"
printf '%s\n' "ok payload external pin"

if grep -F 'pin-boot0.sh' "$ROOT/image/emmc-payload.sh"; then
    emmc_fail "payload mints a pin with pin-boot0.sh"
fi
printf '%s\n' "ok payload does not self-pin"

# 64-hex external pin of the wrong digest. Replacing the compare with true
# would stage.
emmc_prepare
printf '%s\n' '0000000000000000000000000000000000000000000000000000000000000000' \
    > "$T/boot0.external.hex.bad"
export PF_BOOT0_PIN=$T/boot0.external.hex.bad
expect_pin_refuse "hex pin mismatch"

# A symlinked external pin is not an anchor.
emmc_prepare
ln -s "$T/boot0.external.pin" "$T/boot0.pin.link"
export PF_BOOT0_PIN=$T/boot0.pin.link
expect_pin_refuse "symlink pin"

# PF_BOOT0_PIN is a test-only override. Production ignores it even when
# the pin file matches, and then requires PF_LIB.
emmc_prepare
emmc_source
unset PF_INSTALLER_TEST || true
export PF_BOOT0_PIN=$T/boot0.external.pin
unset PF_LIB || true
if pf_emmc_boot0_external_match "$T/p1/boot0.sha256"; then
    emmc_fail "production PF_BOOT0_PIN was honored"
fi
printf '%s\n' "ok production ignores PF_BOOT0_PIN"
export PF_INSTALLER_TEST=1

# No PF_LIB and no (or ignored) PF_BOOT0_PIN must fail closed.
emmc_prepare
_sha=$(emmc_sha_now)
emmc_source
set +e
(
    unset PF_BOOT0_PIN || true
    unset PF_LIB || true
    pf_emmc_stage
) >"$T/stage.out" 2>"$T/stage.err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "no PF_LIB stage returned 0"
fi
if [ "$(emmc_sha_now)" != "$_sha" ]; then
    emmc_fail "no PF_LIB wrote the user image"
fi
if [ -f "$T/p1/install/boot0.bin" ] || [ -f "$T/p1/install/boot0.sha256" ]; then
    emmc_fail "no PF_LIB staged boot0"
fi
if ! grep -q 'E-20' "$PF_LOG" "$T/stage.err" "$T/stage.out"; then
    emmc_fail "no PF_LIB missing E-20"
fi
printf '%s\n' "ok no PF_LIB"

# Payload must refuse a symlinked pin even when the target bytes match.
make_payload
"$ROOT/image/pin-boot0.sh" "$payload_src/u-boot-emmc.bin" "$T/payload.good.pin"
ln -s "$T/payload.good.pin" "$T/payload.pin.link"
PF_BOOT0_PIN=$T/payload.pin.link
export PF_BOOT0_PIN
_prc=$(run_payload)
if [ "$_prc" -eq 0 ] || grep -q 'emmc-payload: staged' "$T/pay.out" "$T/pay.err"; then
    emmc_fail "payload staged a symlinked pin"
fi
if [ -f "$payload_dest/boot0.sha256" ]; then
    emmc_fail "payload left a pin after a symlink pin"
fi
printf '%s\n' "ok payload symlink pin"

echo "test_boot0_pin ok"
