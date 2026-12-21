#!/bin/sh
# check-boot0-pin.sh rejects a missing, short, non-hex, uppercase, whitespace,
# or mismatched pin. A well-formed pin that matches the binary passes and
# can emit the raw 32-byte digest. No docker. No block device.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CHECK=$ROOT/image/uboot/check-boot0-pin.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/boot0-pin-file.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_boot0_pin_file: $*" >&2
    exit 1
}

printf 'u-boot-emmc-fixture\n' > "$T/bin"
python3 - "$T/bin" "$T/good.pin" << 'PY'
import hashlib, sys
digest = hashlib.sha256(open(sys.argv[1], "rb").read()).hexdigest()
open(sys.argv[2], "w").write(digest + "\n")
PY
GOOD=$(tr -d '\n' < "$T/good.pin")

expect_fail() {
    _name=$1
    shift
    set +e
    "$CHECK" "$@" >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        fail "$_name: checker returned 0"
    fi
    printf '%s\n' "ok $_name"
}

expect_ok() {
    _name=$1
    shift
    set +e
    "$CHECK" "$@" >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        cat "$T/err" >&2
        fail "$_name: checker failed"
    fi
    printf '%s\n' "ok $_name"
}

expect_ok "matching pin" "$T/bin" "$T/good.pin"
expect_ok "matching pin with raw out" "$T/bin" "$T/good.pin" "$T/raw"
_rsz=$(stat -c %s "$T/raw")
if [ "$_rsz" -ne 32 ]; then
    fail "raw out is $_rsz bytes"
fi
python3 - "$T/good.pin" "$T/raw" << 'PY' || fail "raw out is not the committed digest"
import sys
hex_s = open(sys.argv[1], "r", encoding="ascii").read().strip()
raw = open(sys.argv[2], "rb").read()
if bytes.fromhex(hex_s) != raw or len(raw) != 32:
    sys.exit(1)
PY
printf '%s\n' "ok raw 32-byte decode"

expect_fail "missing pin" "$T/bin" "$T/missing.pin"
expect_fail "missing binary" "$T/missing.bin" "$T/good.pin"

ln -s "$T/good.pin" "$T/pin.link"
expect_fail "symlink pin" "$T/bin" "$T/pin.link"
ln -s "$T/bin" "$T/bin.link"
expect_fail "symlink binary" "$T/bin.link" "$T/good.pin"

printf '%s' "$GOOD" > "$T/nonewline.pin"
expect_fail "missing newline" "$T/bin" "$T/nonewline.pin"

printf '%s\n\n' "$GOOD" > "$T/twonl.pin"
expect_fail "two newlines" "$T/bin" "$T/twonl.pin"

printf '%s\r\n' "$GOOD" > "$T/crlf.pin"
expect_fail "crlf pin" "$T/bin" "$T/crlf.pin"

printf '%s \n' "$GOOD" > "$T/trailsp.pin"
expect_fail "trailing space before newline" "$T/bin" "$T/trailsp.pin"

printf ' %s\n' "$GOOD" > "$T/leadsp.pin"
expect_fail "leading space" "$T/bin" "$T/leadsp.pin"

printf '%s\n' "$(printf '%s' "$GOOD" | tr 'abcdef' 'ABCDEF')" > "$T/upper.pin"
expect_fail "uppercase hex" "$T/bin" "$T/upper.pin"

printf '%s\n' "${GOOD%?}G" > "$T/nonhex.pin"
expect_fail "non-hex" "$T/bin" "$T/nonhex.pin"

printf '%s\n' "${GOOD%?}" > "$T/short.pin"
expect_fail "short pin" "$T/bin" "$T/short.pin"

printf '%s0\n' "$GOOD" > "$T/long.pin"
expect_fail "long pin" "$T/bin" "$T/long.pin"

printf '%s\n' '0000000000000000000000000000000000000000000000000000000000000000' \
    > "$T/zero.pin"
expect_fail "mismatch hash" "$T/bin" "$T/zero.pin"

# ubuild-inner: REPIN prints a hash and exits 1 without writing the pin.
if ! grep -q 'PF_BOOT0_REPIN' "$ROOT/image/ubuild-inner.sh"; then
    fail "ubuild-inner.sh has no PF_BOOT0_REPIN path"
fi
if ! grep -q 'boot0 pin: new hash' "$ROOT/image/ubuild-inner.sh"; then
    fail "ubuild-inner.sh REPIN path does not print the new hash"
fi
# The REPIN branch must exit before check-boot0-pin.sh, and must not
# redirect into the pin file.
if grep -E 'PF_BOOT0_REPIN.*>.*boot0.sha256|>.*boot0.sha256.*PF_BOOT0_REPIN' \
    "$ROOT/image/ubuild-inner.sh"
then
    fail "REPIN path redirects into boot0.sha256"
fi
if awk '
    $0 ~ /PF_BOOT0_REPIN/ { inrep=1 }
    inrep && /check-boot0-pin\.sh/ { found=1 }
    inrep && /exit 1/ { exit (found ? 0 : 1) }
    END { exit 1 }
' "$ROOT/image/ubuild-inner.sh"
then
    fail "REPIN path still runs check-boot0-pin.sh"
fi
printf '%s\n' "ok REPIN path does not write the pin"

# Epoch override is eMMC-only and after the SD make.
if ! grep -n 'SOURCE_DATE_EPOCH=$_emmc_epoch' "$ROOT/image/ubuild-inner.sh" \
    | awk -F: 'NR==1 { print $1 }' > "$T/epoch.line"
then
    fail "ubuild-inner.sh does not set SOURCE_DATE_EPOCH from emmc-epoch.txt"
fi
_epoch_line=$(cat "$T/epoch.line")
_sd_line=$(grep -n 'make -C "$src" O="$O" -j' "$ROOT/image/ubuild-inner.sh" \
    | head -n 1 | awk -F: '{ print $1 }')
if [ -z "$_sd_line" ] || [ "$_epoch_line" -le "$_sd_line" ]; then
    fail "eMMC epoch override is not after the SD make"
fi
printf '%s\n' "ok eMMC epoch is after the SD make"

echo "test_boot0_pin_file ok"
