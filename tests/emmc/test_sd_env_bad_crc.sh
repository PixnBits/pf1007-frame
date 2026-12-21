#!/bin/sh
# A present uboot.env with a bad CRC must not be replaced.
# store set and store clear fail and leave the bytes alone.
# A missing file may still be created on set. No block device.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/emmc-write.sh"

fail() {
    printf '%s\n' "test_sd_env_bad_crc: $*" >&2
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/sd-env-bad-crc.XXXXXX")
pf_tmp_register "$T"
cleanup() {
    rm -rf "$T"
}
trap cleanup EXIT

ENV=$T/uboot.env
SIZE=65536

python3 - "$T" "$SIZE" << 'PY'
import sys, zlib
dest, size_s = sys.argv[1], int(sys.argv[2])
body_len = size_s - 4
raw = b"bootcmd=evil\0marker=stay\0"
body = bytearray(body_len)
body[:len(raw)] = raw
crc = zlib.crc32(bytes(body)) & 0xFFFFFFFF
blob = crc.to_bytes(4, "little") + bytes(body)
blob = bytes([blob[0] ^ 0xFF]) + blob[1:]
open(dest + "/bad.env", "wb").write(blob)
# Good CRC, an extra pair, no one-shot flag.
raw = b"other=keep\0"
body = bytearray(body_len)
body[:len(raw)] = raw
crc = zlib.crc32(bytes(body)) & 0xFFFFFFFF
open(dest + "/good.env", "wb").write(crc.to_bytes(4, "little") + bytes(body))
PY

cp "$T/bad.env" "$ENV"
before=$(sha256sum "$ENV" | awk '{ print $1 }')

run_store() {
    _op=$1
    set +e
    pf_emmc_boot0_env_py store "$_op" "$ENV" "$SIZE" >"$T/${_op}.out" 2>"$T/${_op}.err"
    _rc=$?
    set -e
    printf '%s\n' "$_rc"
}

bad=0
rc=$(run_store set)
after=$(sha256sum "$ENV" | awk '{ print $1 }')
if [ "$rc" -eq 0 ] || [ "$before" != "$after" ]; then
    printf '%s\n' "store set on bad CRC rc=$rc changed=$([ "$before" = "$after" ] && echo no || echo yes)" >&2
    bad=1
fi
if [ -e "$ENV.tmp" ]; then
    printf '%s\n' "store set left $ENV.tmp" >&2
    bad=1
fi

cp "$T/bad.env" "$ENV"
rc=$(run_store clear)
after=$(sha256sum "$ENV" | awk '{ print $1 }')
if [ "$rc" -eq 0 ] || [ "$before" != "$after" ]; then
    printf '%s\n' "store clear on bad CRC rc=$rc changed=$([ "$before" = "$after" ] && echo no || echo yes)" >&2
    bad=1
fi
if [ -e "$ENV.tmp" ]; then
    printf '%s\n' "store clear left $ENV.tmp" >&2
    bad=1
fi
if [ "$bad" -ne 0 ]; then
    fail "bad CRC store rewrote or accepted the file"
fi
printf '%s\n' "ok bad CRC store set and clear leave the file unchanged"

cp "$T/bad.env" "$ENV"
set +e
pf_emmc_boot0_env_py render check "$ENV" "$SIZE" >"$T/check.out" 2>"$T/check.err"
rc=$?
set -e
after=$(sha256sum "$ENV" | awk '{ print $1 }')
if [ "$rc" -eq 0 ] || [ "$before" != "$after" ]; then
    fail "check on bad CRC rc=$rc"
fi
printf '%s\n' "ok check rejects a bad CRC and does not write"

rm -f "$ENV"
if ! pf_emmc_boot0_env_py store set "$ENV" "$SIZE" >"$T/new.out" 2>"$T/new.err"; then
    cat "$T/new.err" >&2
    fail "store set on a missing file failed"
fi
python3 - "$ENV" "$SIZE" << 'PY' || fail "missing-file set payload"
import sys, zlib
path, size = sys.argv[1], int(sys.argv[2])
blob = open(path, "rb").read()
if len(blob) != size:
    sys.exit("size")
data = blob[4:]
crc = int.from_bytes(blob[:4], "little")
if (zlib.crc32(data) & 0xFFFFFFFF) != crc:
    sys.exit("crc")
pairs = {}
for item in data.split(b"\0"):
    if not item or b"=" not in item:
        continue
    k, v = item.split(b"=", 1)
    pairs[k.decode()] = v.decode()
if pairs.get("pf_emmc_boot0") != "1":
    sys.exit("flag %r" % pairs)
PY
printf '%s\n' "ok missing file is created on set"

cp "$T/good.env" "$ENV"
if ! pf_emmc_boot0_env_py store set "$ENV" "$SIZE" >"$T/keep.out" 2>"$T/keep.err"; then
    cat "$T/keep.err" >&2
    fail "store set on a good CRC failed"
fi
python3 - "$ENV" "$SIZE" << 'PY' || fail "good CRC set dropped a pair"
import sys, zlib
path, size = sys.argv[1], int(sys.argv[2])
blob = open(path, "rb").read()
data = blob[4:]
crc = int.from_bytes(blob[:4], "little")
if (zlib.crc32(data) & 0xFFFFFFFF) != crc:
    sys.exit("crc")
pairs = {}
for item in data.split(b"\0"):
    if not item or b"=" not in item:
        continue
    k, v = item.split(b"=", 1)
    pairs[k.decode()] = v.decode()
if pairs.get("other") != "keep" or pairs.get("pf_emmc_boot0") != "1":
    sys.exit("pairs %r" % pairs)
PY
printf '%s\n' "ok good CRC set keeps existing pairs"

echo "test_sd_env_bad_crc ok"
