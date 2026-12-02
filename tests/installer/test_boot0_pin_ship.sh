#!/bin/sh
# Production boot0 pin is packed in the initramfs. Generated from a
# just-built u-boot-emmc.bin. This test uses a fixture binary. It does
# not commit vendor firmware or a made-up pin.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

fail() {
    printf '%s\n' "test_boot0_pin_ship: $*" >&2
    exit 1
}

list=$ROOT/image/initramfs/list.txt.in
if ! grep -q '^file /usr/lib/pf1007/boot0.sha256 @IMAGE@/boot0.sha256 644 0 0$' \
    "$list"
then
    fail "list.txt.in does not ship /usr/lib/pf1007/boot0.sha256 mode 644 root:root"
fi
printf '%s\n' "ok list.txt.in pin line"

if grep -n 'k_logical' -A5 "$ROOT/src/update/manifest.c" | grep -q boot0; then
    fail "k_logical includes boot0"
fi
printf '%s\n' "ok signed manifest has no boot0 field"

T=$(mktemp -d "${TMPDIR:-/tmp}/boot0-pin-ship.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
    pf_tmp_shutdown
}
trap cleanup EXIT

# Missing binary fails closed. Do not invent a pin.
mkdir -p "$T/missing"
stub_list_sources "$ROOT" "$T/missing"
rm -f "$T/missing/u-boot-emmc.bin" "$T/missing/boot0.sha256"
set +e
env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$T/missing" \
    "$ROOT/image/initramfs/gen.sh" >"$T/miss.out" 2>"$T/miss.err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    fail "gen.sh succeeded without u-boot-emmc.bin"
fi
if [ -f "$T/missing/boot0.sha256" ]; then
    fail "gen.sh wrote a pin without a binary"
fi
if ! grep -q 'boot0 pin' "$T/miss.err" "$T/miss.out"; then
    fail "gen.sh missing boot0 pin error"
fi
printf '%s\n' "ok gen.sh fail-closed without binary"

# Fixture binary produces a real 32-byte pin that matches it.
mkdir -p "$T/ok"
stub_list_sources "$ROOT" "$T/ok"
printf 'u-boot-emmc-fixture\n' > "$T/ok/u-boot-emmc.bin"
env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$T/ok" \
    "$ROOT/image/initramfs/gen.sh" >"$T/ok.out" 2>"$T/ok.err" \
    || {
        cat "$T/ok.err" >&2
        fail "gen.sh failed with a fixture binary"
    }
if [ -L "$T/ok/boot0.sha256" ] || [ ! -f "$T/ok/boot0.sha256" ]; then
    fail "gen.sh did not write a regular pin"
fi
_psz=$(stat -c %s "$T/ok/boot0.sha256")
if [ "$_psz" -ne 32 ]; then
    fail "packed pin is $_psz bytes, want 32"
fi
python3 -c 'import hashlib, sys
pin = open(sys.argv[1], "rb").read()
digest = hashlib.sha256(open(sys.argv[2], "rb").read()).digest()
if pin != digest or len(pin) != 32:
    sys.exit(1)
' "$T/ok/boot0.sha256" "$T/ok/u-boot-emmc.bin" \
    || fail "packed pin does not match the fixture binary"
if ! grep -q '^file /usr/lib/pf1007/boot0.sha256 .* 644 0 0$' \
    "$T/ok/initramfs/list.txt"
then
    fail "generated list.txt missing packed pin"
fi
printf '%s\n' "ok gen.sh ships a matching pin"

# Flag=1 derives the packed pin from the committed file, not from a self-hash.
# A fixture that is not the committed pin must fail and must not write a pin.
mkdir -p "$T/flag1"
stub_list_sources "$ROOT" "$T/flag1"
printf 'u-boot-emmc-fixture\n' > "$T/flag1/u-boot-emmc.bin"
rm -f "$T/flag1/boot0.sha256"
set +e
env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$T/flag1" \
    PF_REQUIRE_REAL_UBOOT_EMMC=1 \
    "$ROOT/image/initramfs/gen.sh" >"$T/flag1.out" 2>"$T/flag1.err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    fail "flag=1 accepted a fixture that is not the committed pin"
fi
if [ -f "$T/flag1/boot0.sha256" ]; then
    fail "flag=1 wrote a pin for a fixture mismatch"
fi
printf '%s\n' "ok flag=1 refuses a fixture that is not the committed pin"

# Packed pin is the committed file decoded to 32 raw bytes. Needs a binary
# that matches the pin (the real eMMC U-Boot from image-uboot).
if [ -f "$ROOT/image/uboot/boot0.sha256" ] \
    && [ -f "$ROOT/out/image/u-boot-emmc.bin" ]
then
    mkdir -p "$T/committed"
    stub_list_sources "$ROOT" "$T/committed"
    cp "$ROOT/out/image/u-boot-emmc.bin" "$T/committed/u-boot-emmc.bin"
    rm -f "$T/committed/boot0.sha256"
    env -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
        PF_GEN_OUT="$T/committed" \
        PF_REQUIRE_REAL_UBOOT_EMMC=1 \
        "$ROOT/image/initramfs/gen.sh" >"$T/committed.out" 2>"$T/committed.err" \
        || {
            cat "$T/committed.err" >&2
            fail "flag=1 failed with the real eMMC binary"
        }
    python3 - "$ROOT/image/uboot/boot0.sha256" "$T/committed/boot0.sha256" \
        << 'PY' || fail "packed pin was not decoded from the committed file"
import sys
hex_s = open(sys.argv[1], "rb").read()
if not hex_s.endswith(b"\n") or hex_s.count(b"\n") != 1:
    sys.exit(1)
raw = open(sys.argv[2], "rb").read()
if bytes.fromhex(hex_s[:-1].decode("ascii")) != raw or len(raw) != 32:
    sys.exit(1)
PY
    printf '%s\n' "ok flag=1 packed pin is the committed file"
else
    printf '%s\n' "ok flag=1 packed pin check deferred (no real binary yet)"
fi

if grep -n 'image_ship_committed_boot0_pin' -A20 "$ROOT/image/initramfs/gen.sh" \
    | grep -q 'pin-boot0.sh'
then
    fail "committed pin path still calls pin-boot0.sh"
fi
printf '%s\n' "ok committed pin path does not self-hash"

echo "test_boot0_pin_ship ok"
