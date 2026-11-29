#!/bin/sh
# Mutation tests for image/uboot/check-emmc-spl.py. No docker, no network,
# no block device. mktemp under ${TMPDIR:-/tmp}.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
CHECK=$ROOT/image/uboot/check-emmc-spl.py
T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-spl.XXXXXX")
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_emmc_spl_check: $*" >&2
    exit 1
}

python3 - "$T/good.bin" << 'PY'
import struct, sys
p = bytearray(0x8010)
p[4:12] = b"eGON.BT0"
struct.pack_into("<I", p, 0x10, 0x1000)
p[0x20] = 1
struct.pack_into(">I", p, 0x8000, 0x27051956)
open(sys.argv[1], "wb").write(p)
PY

if ! python3 "$CHECK" "$T/good.bin" >"$T/good.out" 2>"$T/good.err"; then
    cat "$T/good.err" >&2
    fail "known-good binary was rejected"
fi

# FIT/FDT magic at 0x8000 is also a valid U-Boot proper header.
python3 - "$T/good.bin" "$T/fit.bin" << 'PY'
import struct, sys
p = bytearray(open(sys.argv[1], "rb").read())
struct.pack_into(">I", p, 0x8000, 0xD00DFEED)
open(sys.argv[2], "wb").write(p)
PY
if ! python3 "$CHECK" "$T/fit.bin" >"$T/fit.out" 2>"$T/fit.err"; then
    cat "$T/fit.err" >&2
    fail "FIT-magic binary was rejected"
fi

caught=0
total=0
survived=

run_mut() {
    _name=$1
    _file=$2
    total=$((total + 1))
    set +e
    python3 "$CHECK" "$_file" >"$T/mut.out" 2>"$T/mut.err"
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

# SPL end 0x5e01: last non-zero at 0x5e00 inside the eGON length window.
python3 - "$T/good.bin" "$T/splend.bin" << 'PY'
import struct, sys
p = bytearray(open(sys.argv[1], "rb").read())
struct.pack_into("<I", p, 0x10, 0x6000)
p[0x5E00] = 1
open(sys.argv[2], "wb").write(p)
PY
run_mut "SPL end 0x5e01" "$T/splend.bin"

python3 - "$T/good.bin" "$T/hdrlen.bin" << 'PY'
import struct, sys
p = bytearray(open(sys.argv[1], "rb").read())
struct.pack_into("<I", p, 0x10, 0x8001)
open(sys.argv[2], "wb").write(p)
PY
run_mut "eGON length 0x8001" "$T/hdrlen.bin"

python3 - "$T/good.bin" "$T/noegon.bin" << 'PY'
import sys
p = bytearray(open(sys.argv[1], "rb").read())
p[4:12] = b"XXXXXXXX"
open(sys.argv[2], "wb").write(p)
PY
run_mut "missing eGON" "$T/noegon.bin"

python3 - "$T/good.bin" "$T/nomagic.bin" << 'PY'
import struct, sys
p = bytearray(open(sys.argv[1], "rb").read())
struct.pack_into(">I", p, 0x8000, 0)
open(sys.argv[2], "wb").write(p)
PY
run_mut "missing U-Boot proper magic" "$T/nomagic.bin"

# 0x2000 + len = 0xF0001 -> len = 0xEE001
python3 - "$T/big.bin" << 'PY'
import struct, sys
n = 0xF0001 - 0x2000
p = bytearray(n)
p[4:12] = b"eGON.BT0"
struct.pack_into("<I", p, 0x10, 0x1000)
p[0x20] = 1
struct.pack_into(">I", p, 0x8000, 0x27051956)
open(sys.argv[1], "wb").write(p)
PY
run_mut "total size 0x2000+len=0xF0001" "$T/big.bin"

printf 'u-boot-emmc-fixture\n' > "$T/fixture.bin"
run_mut "tests/fw text fixture" "$T/fixture.bin"

printf 'emmc spl mutations: %s/%s caught\n' "$caught" "$total"
if [ -n "$survived" ]; then
    fail "mutations survived:$survived"
fi
if [ "$caught" -ne "$total" ] || [ "$total" -eq 0 ]; then
    fail "caught $caught of $total"
fi
echo "test_emmc_spl_check ok"
