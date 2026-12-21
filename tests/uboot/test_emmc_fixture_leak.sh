#!/bin/sh
# PF_REQUIRE_REAL_UBOOT_EMMC=1 must reject a non-eGON fixture at the
# u-boot-emmc.bin gen.sh actually pins ($OUT first, then the host image
# dir). Unset, empty, and 0 keep the text fixture for direct callers.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-leak.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_emmc_fixture_leak: $*" >&2
    exit 1
}

write_good() {
    # Same eGON rules as image/uboot/check-emmc-spl.py: length 0x2000,
    # checksum with stamp 0x5F0A6C39, 0xff pad through 0x8000.
    python3 - "$1" << 'PY'
import struct, sys
STAMP = 0x5F0A6C39
length = 0x2000
p = bytearray(0x8010)
p[4:12] = b"eGON.BT0"
struct.pack_into("<I", p, 0x10, length)
p[0x20] = 1
for i in range(length, 0x8000):
    p[i] = 0xFF
struct.pack_into(">I", p, 0x8000, 0x27051956)
total = 0
for off in range(0, length, 4):
    word = STAMP if off == 0xC else struct.unpack_from("<I", p, off)[0]
    total = (total + word) & 0xFFFFFFFF
struct.pack_into("<I", p, 0xC, total)
open(sys.argv[1], "wb").write(p)
PY
}

prepare_out() {
    _out=$1
    mkdir -p "$_out" "$T/frame"
    # The third argument does not export PF_FRAME_DIR. gen.sh reads it.
    PF_FRAME_DIR=$T/frame
    export PF_FRAME_DIR
    stub_list_sources "$ROOT" "$_out" "$T/frame"
}

# Extra env words follow the output directory. The flag is cleared first.
run_gen() {
    _out=$1
    shift
    set +e
    env -u PF_FIRMWARE_DIR -u PF_FIRMWARE_CONFIRM -u PF_DEV_CONSOLE_CONFIRM \
        -u PF_REQUIRE_REAL_UBOOT_EMMC -u PF_GEN_REL \
        PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
        PF_GEN_OUT="$_out" \
        "$@" \
        "$ROOT/image/initramfs/gen.sh" >"$T/gen.out" 2>"$T/gen.err"
    _rc=$?
    set -e
}

expect_pin() {
    _out=$1
    _pin=$_out/boot0.sha256
    if [ -L "$_pin" ] || [ ! -f "$_pin" ]; then
        fail "$_out: gen.sh did not write a regular pin"
    fi
    _psz=$(stat -c %s "$_pin")
    if [ "$_psz" -ne 32 ]; then
        fail "$_out: pin is $_psz bytes, want 32"
    fi
}

# (a) The text fixture is not an eMMC image.
prepare_out "$T/image"
if ! grep -qx 'u-boot-emmc-fixture' "$T/image/u-boot-emmc.bin"; then
    fail "stub fixture is not the text fixture"
fi
set +e
python3 "$ROOT/image/uboot/check-emmc-spl.py" "$T/image/u-boot-emmc.bin" \
    >"$T/chk.out" 2>"$T/chk.err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    fail "check-emmc-spl.py accepted the text fixture"
fi
if ! grep -q 'eGON' "$T/chk.err" "$T/chk.out"; then
    fail "fixture rejection did not mention eGON"
fi
printf '%s\n' "ok fixture rejected by check-emmc-spl.py"

# (b) Flag on: gen.sh refuses the fixture and does not pin it.
# stub_list_sources plants a placeholder pin; drop it so the assertion
# sees only what this gen.sh run writes.
prepare_out "$T/req"
rm -f "$T/req/boot0.sha256"
run_gen "$T/req" PF_REQUIRE_REAL_UBOOT_EMMC=1
if [ "$_rc" -eq 0 ]; then
    fail "gen.sh accepted the text fixture with PF_REQUIRE_REAL_UBOOT_EMMC=1"
fi
if ! grep -q 'boot0 pin: u-boot-emmc.bin is not a real eMMC U-Boot' \
    "$T/gen.err"
then
    cat "$T/gen.err" >&2
    fail "missing real-U-Boot refusal"
fi
if [ -e "$T/req/boot0.sha256" ]; then
    fail "fixture run left boot0.sha256"
fi
printf '%s\n' "ok gen.sh rejects fixture when the flag is 1"

# Flag unset, empty, and 0 still pin the fixture.
prepare_out "$T/open"
run_gen "$T/open"
if [ "$_rc" -ne 0 ]; then
    cat "$T/gen.err" >&2
    fail "gen.sh rejected the fixture with the flag unset"
fi
expect_pin "$T/open"
printf '%s\n' "ok fixture allowed when the flag is unset"

prepare_out "$T/empty"
run_gen "$T/empty" PF_REQUIRE_REAL_UBOOT_EMMC=
if [ "$_rc" -ne 0 ]; then
    cat "$T/gen.err" >&2
    fail "gen.sh rejected the fixture with the flag empty"
fi
expect_pin "$T/empty"
printf '%s\n' "ok fixture allowed when the flag is empty"

prepare_out "$T/zero"
run_gen "$T/zero" PF_REQUIRE_REAL_UBOOT_EMMC=0
if [ "$_rc" -ne 0 ]; then
    cat "$T/gen.err" >&2
    fail "gen.sh rejected the fixture with the flag 0"
fi
expect_pin "$T/zero"
printf '%s\n' "ok fixture allowed when the flag is 0"

prepare_out "$T/good"
write_good "$T/good/u-boot-emmc.bin"
rm -f "$T/good/boot0.sha256"
run_gen "$T/good" PF_REQUIRE_REAL_UBOOT_EMMC=1
if [ "$_rc" -eq 0 ]; then
    fail "gen.sh accepted a synthetic image that is not the committed pin"
fi
if [ -e "$T/good/boot0.sha256" ]; then
    fail "synthetic mismatch left boot0.sha256"
fi
printf '%s\n' "ok synthetic image refused when it is not the committed pin"

# Matching pin: copy image/ so the committed file can be the synthetic hash.
match=$T/match-root
make_script_root "$match"
rm -f "$match/image"
mkdir -p "$match/image"
cp -a "$ROOT/image/." "$match/image/"
mkdir -p "$match/out/image"
write_good "$match/out/image/u-boot-emmc.bin"
python3 - "$match/out/image/u-boot-emmc.bin" "$match/image/uboot/boot0.sha256" << 'PY'
import hashlib, sys
digest = hashlib.sha256(open(sys.argv[1], "rb").read()).hexdigest()
open(sys.argv[2], "w").write(digest + "\n")
PY
stub_list_sources "$match" "$match/out/image"
write_good "$match/out/image/u-boot-emmc.bin"
rm -f "$match/out/image/boot0.sha256"
set +e
env -u PF_FIRMWARE_DIR -u PF_FIRMWARE_CONFIRM -u PF_DEV_CONSOLE_CONFIRM \
    -u PF_REQUIRE_REAL_UBOOT_EMMC -u PF_GEN_REL \
    PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=0 \
    PF_GEN_OUT="$match/out/image" \
    PF_REQUIRE_REAL_UBOOT_EMMC=1 \
    "$match/image/initramfs/gen.sh" >"$T/match.out" 2>"$T/match.err"
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    cat "$T/match.err" >&2
    fail "gen.sh rejected a synthetic image that matches the committed pin"
fi
expect_pin "$match/out/image"
python3 - "$match/image/uboot/boot0.sha256" "$match/out/image/boot0.sha256" << 'PY' \
    || fail "packed pin was not decoded from the committed file"
import sys
hex_s = open(sys.argv[1], "r", encoding="ascii").read().strip()
raw = open(sys.argv[2], "rb").read()
if bytes.fromhex(hex_s) != raw or len(raw) != 32:
    sys.exit(1)
PY
printf '%s\n' "ok matching committed pin is packed as raw 32 bytes"

prepare_out "$T/garbage"
rm -f "$T/garbage/boot0.sha256"
run_gen "$T/garbage" PF_REQUIRE_REAL_UBOOT_EMMC=garbage
if [ "$_rc" -eq 0 ]; then
    fail "PF_REQUIRE_REAL_UBOOT_EMMC=garbage was accepted"
fi
if ! grep -q 'PF_REQUIRE_REAL_UBOOT_EMMC must be unset, empty, 0, or 1' \
    "$T/gen.err"
then
    cat "$T/gen.err" >&2
    fail "garbage flag did not fail closed"
fi
if [ -e "$T/garbage/boot0.sha256" ]; then
    fail "garbage flag left boot0.sha256"
fi
printf '%s\n' "ok garbage flag fails closed"

# OUT has the fixture. The host image dir has a valid image. The guard
# must still fail, which shows it checked the file gen.sh pins.
# make_script_root symlinks image/ so gen.sh's ROOT is this temp tree
# and out/ is created here. The repository out/ is not read or written.
# PF_DEV_CONSOLE=1 is required: a release build refuses out/image-devconsole
# before the boot0 check. Confirm matches the make command line.
fake=$T/fake-root
make_script_root "$fake"
mkdir -p "$fake/out/image" "$fake/out/image-devconsole"
write_good "$fake/out/image/u-boot-emmc.bin"
printf 'u-boot-emmc-fixture\n' > "$fake/out/image-devconsole/u-boot-emmc.bin"
_host=$fake/out/image/u-boot-emmc.bin
_host_sum=$(sha256sum "$_host")
set +e
env -u PF_FIRMWARE_DIR -u PF_FIRMWARE_CONFIRM -u PF_REQUIRE_REAL_UBOOT_EMMC \
    -u PF_GEN_REL \
    PF_NO_FIRMWARE=1 PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 \
    PF_REQUIRE_REAL_UBOOT_EMMC=1 \
    PF_GEN_OUT="$fake/out/image-devconsole" \
    "$fake/image/initramfs/gen.sh" >"$T/outfirst.out" 2>"$T/outfirst.err"
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    cat "$T/outfirst.err" >&2
    fail "OUT fixture was accepted while the host image is valid"
fi
if ! grep -q 'boot0 pin: u-boot-emmc.bin is not a real eMMC U-Boot' \
    "$T/outfirst.err"
then
    cat "$T/outfirst.err" >&2
    fail "OUT-first missing real-U-Boot refusal"
fi
if ! grep -q 'eGON' "$T/outfirst.err"; then
    fail "OUT-first did not reject the fixture bytes"
fi
if grep -q 'check-emmc-spl ok' "$T/outfirst.out" "$T/outfirst.err"; then
    fail "OUT-first checker accepted a file"
fi
if [ "$(sha256sum "$_host")" != "$_host_sum" ]; then
    fail "OUT-first changed the host u-boot-emmc.bin"
fi
if [ -e "$fake/out/image/boot0.sha256" ]; then
    fail "OUT-first wrote boot0.sha256 next to the host image"
fi
if [ -e "$fake/out/image-devconsole/boot0.sha256" ]; then
    fail "OUT-first left boot0.sha256 under OUT"
fi
printf '%s\n' "ok OUT fixture fails even when the host image is valid"

# (c) Both image recipes pass the flag on the gen.sh line.
python3 - "$ROOT/Makefile" << 'PY' || fail "Makefile gen.sh flag"
import sys
text = open(sys.argv[1], encoding="utf-8").read().splitlines()

def recipe(target):
    try:
        start = next(i for i, ln in enumerate(text) if ln.startswith(target + ":"))
    except StopIteration:
        sys.exit("no %s target" % target)
    body = []
    for ln in text[start + 1:]:
        if ln.startswith("\t"):
            body.append(ln)
            continue
        if not ln.strip() or ln.startswith("#"):
            if body:
                break
            continue
        break
    return body

for target in ("image-initramfs", "image-gen"):
    body = recipe(target)
    gen = [ln for ln in body if "initramfs/gen.sh" in ln]
    if len(gen) != 1:
        sys.exit("%s has %d gen.sh lines" % (target, len(gen)))
    if "PF_REQUIRE_REAL_UBOOT_EMMC=1" not in gen[0]:
        sys.exit("%s gen.sh line does not pass PF_REQUIRE_REAL_UBOOT_EMMC=1" % target)
    if "check-emmc-spl.py" in "\n".join(body):
        sys.exit("%s still runs check-emmc-spl.py itself" % target)
print("ok image-initramfs and image-gen pass PF_REQUIRE_REAL_UBOOT_EMMC=1")
PY

echo "test_emmc_fixture_leak ok"
