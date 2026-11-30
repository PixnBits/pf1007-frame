#!/bin/sh
# Mutation tests for image/uboot/check-emmc-spl.py. No docker, no network,
# no block device. mktemp under ${TMPDIR:-/tmp}.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
CHECK=$ROOT/image/uboot/check-emmc-spl.py
T=$(mktemp -d "${TMPDIR:-/tmp}/emmc-spl.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

fail() {
    printf '%s\n' "test_emmc_spl_check: $*" >&2
    exit 1
}

# Checksum matches tools/mksunxiboot.c gen_check_sum (stamp 0x5F0A6C39).
# Pad matches arch/arm/dts/sunxi-u-boot.dtsi pad-byte 0xff to 0x8000.
python3 - "$T" << 'PY'
import struct, sys
from pathlib import Path

out = Path(sys.argv[1])
STAMP = 0x5F0A6C39
SUM_OFF = 0xC
SPL_WINDOW = 0x8000
IH_MAGIC = 0x27051956
FDT_MAGIC = 0xD00DFEED

def checksum(data, length):
    total = 0
    for off in range(0, length, 4):
        if off == SUM_OFF:
            word = STAMP
        else:
            word = struct.unpack_from("<I", data, off)[0]
        total = (total + word) & 0xFFFFFFFF
    return total

def build(length, file_size, spl_at=0x20, spl_val=1, magic=IH_MAGIC, do_sum=True):
    p = bytearray(file_size)
    p[4:12] = b"eGON.BT0"
    if file_size >= 0x14:
        struct.pack_into("<I", p, 0x10, length)
    if 0 <= spl_at < file_size:
        p[spl_at] = spl_val
    pad_end = min(SPL_WINDOW, file_size)
    if 0 < length < pad_end:
        for i in range(length, pad_end):
            p[i] = 0xFF
    if file_size >= SPL_WINDOW + 4:
        struct.pack_into(">I", p, SPL_WINDOW, magic)
    if (
        do_sum
        and length >= 4
        and length <= file_size
        and length % 4 == 0
    ):
        struct.pack_into("<I", p, SUM_OFF, checksum(p, length))
    return p

def save(name, blob):
    (out / name).write_bytes(blob)

# Known-good: length is 1 * BLOCK_SIZE (0x2000). Real images use 0x6000.
good = build(0x2000, 0x8010)
save("good.bin", good)
fit = bytearray(good)
struct.pack_into(">I", fit, SPL_WINDOW, FDT_MAGIC)
save("fit.bin", fit)

# SPL end 0x5e01 inside a valid 0x6000 eGON length. Pad after that is 0xff.
save("splend.bin", build(0x6000, 0x8010, spl_at=0x5E00, spl_val=1))

# Declared length past the SPL window, not 0x2000-aligned.
save("hdrlen.bin", build(0x8001, 0x8010, do_sum=False))

noegon = bytearray(good)
noegon[4:12] = b"XXXXXXXX"
save("noegon.bin", noegon)

nomagic = bytearray(good)
struct.pack_into(">I", nomagic, SPL_WINDOW, 0)
save("nomagic.bin", nomagic)

# 0x2000 + file size = 0xF0001, which passes the env-start limit by one.
big_n = 0xF0001 - 0x2000
save("big.bin", build(0x2000, big_n))

save("len0.bin", build(0, 0x8010, do_sum=False))
save("short.bin", build(0x100, 0x8010, do_sum=False))
# 0x2200 is a multiple of 0x200 and not of 0x2000.
save("unalign.bin", build(0x2200, 0x8010, do_sum=False))
# Aligned, larger than the file and larger than 0x8000.
save("toolong.bin", build(0xA000, 0x8010, do_sum=False))

under = build(0x2000, 0x8010)
under[0x3000] = 0xA5
save("under.bin", under)

flip = bytearray(good)
stored = struct.unpack_from("<I", flip, SUM_OFF)[0]
struct.pack_into("<I", flip, SUM_OFF, stored ^ 1)
save("flip.bin", flip)

zero = bytearray(good)
struct.pack_into("<I", zero, SUM_OFF, 0)
save("zero.bin", zero)
PY

if ! python3 "$CHECK" "$T/good.bin" >"$T/good.out" 2>"$T/good.err"; then
    cat "$T/good.err" >&2
    fail "known-good binary was rejected"
fi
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

run_mut "SPL end 0x5e01" "$T/splend.bin"
run_mut "eGON length 0x8001" "$T/hdrlen.bin"
run_mut "missing eGON" "$T/noegon.bin"
run_mut "missing U-Boot proper magic" "$T/nomagic.bin"
run_mut "total size 0x2000+len=0xF0001" "$T/big.bin"
printf 'u-boot-emmc-fixture\n' > "$T/fixture.bin"
run_mut "tests/fw text fixture" "$T/fixture.bin"
run_mut "eGON length 0" "$T/len0.bin"
run_mut "eGON length below minimum" "$T/short.bin"
run_mut "eGON length unaligned" "$T/unalign.bin"
run_mut "eGON length greater than file size" "$T/toolong.bin"
run_mut "understated eGON length" "$T/under.bin"
run_mut "eGON checksum single-bit flip" "$T/flip.bin"
run_mut "eGON checksum field zero" "$T/zero.bin"

printf 'emmc spl mutations: %s/%s caught\n' "$caught" "$total"
if [ -n "$survived" ]; then
    fail "mutations survived:$survived"
fi
if [ "$caught" -ne "$total" ] || [ "$total" -eq 0 ]; then
    fail "caught $caught of $total"
fi
echo "test_emmc_spl_check ok"
