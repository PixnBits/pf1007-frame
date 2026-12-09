#!/bin/sh
# raw_sha256 and raw_bytes are one pair. A size is a positive decimal
# of at most 19 digits and at most 9223372036854775807.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/verify.sh"

fail() {
    printf '%s\n' "test_manifest_raw: $*" >&2
    if [ -n "${PF_P3:-}" ] && [ -f "$PF_P3/MANIFEST.txt" ]; then
        printf '%s\n' '--- manifest ---' >&2
        cat "$PF_P3/MANIFEST.txt" >&2 || true
    fi
    exit 1
}

WORK=$(mktemp -d)
pf_tmp_register "$WORK"
trap 'rm -rf "$WORK"' EXIT
PF_P3=$WORK/p3
PF_P1=$WORK/p1
PF_LOG=$WORK/log
mkdir -p "$PF_P3" "$PF_P1/firstboot" "$(dirname "$PF_LOG")"
printf 'x\n' > "$PF_P3/emmc-user.img.gz"
export PF_P3 PF_P1 PF_LOG
export PF_INSTALLER_TEST=1

sha_a=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
sha_b=fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210
bytes_a=15600000000
bytes_b=32
sysfs_b=4096
over=99999999999999999999999999
max64=9223372036854775807
over64=9223372036854775808
nines19=9999999999999999999
u64=18446744073709551615

if [ "${#sha_a}" -ne 64 ] || [ "${#sha_b}" -ne 64 ]; then
    fail "sample sha length"
fi

check_ok() {
    if pf_manifest_bytes_ok "$1"; then
        return 0
    fi
    fail "bytes_ok rejected [$1]"
}

check_bad() {
    if pf_manifest_bytes_ok "$1"; then
        fail "bytes_ok accepted [$1]"
    fi
}

check_bad ''
check_bad 0
check_bad 00
check_bad 01
check_bad 0001
check_bad abc
check_bad 12a
check_bad ' 12'
check_bad "$over64"
check_bad "$nines19"
check_bad "$over"
check_bad "$u64"
check_ok 1
check_ok 9
check_ok 10
check_ok 922337203685477580
check_ok 1000000000000000000
check_ok "$max64"
check_ok "$bytes_a"

clear_pass() {
    unset PF_PASS1_SHA PF_EMMC_BYTES
}

# $1 sha (empty means no raw lines). $2 bytes. $3 path.
canon() {
    _gh=$(sha256sum "$PF_P3/emmc-user.img.gz" | awk '{ print $1 }')
    _gs=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d ' ')
    {
        printf '%s  %s  emmc-user.img.gz\n' "$_gh" "$_gs"
        if [ -n "$1" ]; then
            printf 'raw_sha256=%s\n' "$1"
            printf 'raw_bytes=%s\n' "$2"
        fi
    } > "$3"
}

assert_manifest() {
    canon "$1" "$2" "$WORK/expect.txt"
    # gz_hashed_mtime= is the #76 reuse hint; it is not part of what this test pins.
    grep -v '^gz_hashed_mtime=' "$PF_P3/MANIFEST.txt" > "$WORK/man.cmp"
    if ! cmp -s "$WORK/expect.txt" "$WORK/man.cmp"; then
        printf '%s\n' '--- expect ---' >&2
        cat "$WORK/expect.txt" >&2
        fail "$3"
    fi
    _l1=$(awk 'NR==1 { print; exit }' "$PF_P3/MANIFEST.txt")
    _want=$(awk 'NR==1 { print; exit }' "$WORK/expect.txt")
    if [ "$_l1" != "$_want" ]; then
        fail "$3 line 1"
    fi
    if [ -z "$1" ] && grep -q '^raw_' "$PF_P3/MANIFEST.txt"; then
        fail "$3 wrote raw_*"
    fi
}

assert_lines() {
    pf_manifest_lines "$1" "$2" > "$WORK/lines.out"
    canon "$3" "$4" "$WORK/expect.txt"
    grep -v '^gz_hashed_mtime=' "$WORK/lines.out" > "$WORK/lines.cmp"
    if ! cmp -s "$WORK/expect.txt" "$WORK/lines.cmp"; then
        printf '%s\n' '--- lines ---' >&2
        cat "$WORK/lines.out" >&2
        fail "$5"
    fi
}

assert_lines "$sha_a" "$bytes_a" "$sha_a" "$bytes_a" "lines both"
assert_lines "$sha_a" '' '' '' "lines sha only"
assert_lines '' "$bytes_a" '' '' "lines bytes only"
assert_lines "$sha_a" "$over" '' '' "lines oversize bytes"
assert_lines 'zz' "$bytes_a" '' '' "lines bad sha"
assert_lines "$sha_a" "$max64" "$sha_a" "$max64" "lines max"
assert_lines "$sha_a" "$over64" '' '' "lines over64"
assert_lines "$sha_a" "$u64" '' '' "lines u64"

clear_pass
rm -f "$PF_P3/MANIFEST.txt"
canon '' '' "$PF_P3/MANIFEST.txt"
pf_write_manifest
assert_manifest '' '' "malformed empty raw"

clear_pass
canon '' '' "$PF_P3/MANIFEST.txt"
printf 'not a manifest\nraw_sha256=nope\n' >> "$PF_P3/MANIFEST.txt"
pf_write_manifest
assert_manifest '' '' "malformed text"

clear_pass
canon '' '' "$PF_P3/MANIFEST.txt"
printf 'raw_sha256=%s\n' "$sha_a" >> "$PF_P3/MANIFEST.txt"
PF_EMMC_BYTES=$sysfs_b
export PF_EMMC_BYTES
pf_write_manifest
assert_manifest '' '' "sha only ignores sysfs"
if grep -F "$sysfs_b" "$PF_P3/MANIFEST.txt" >/dev/null; then
    fail "sysfs size landed in the manifest"
fi

clear_pass
canon '' '' "$PF_P3/MANIFEST.txt"
printf 'raw_bytes=%s\n' "$bytes_a" >> "$PF_P3/MANIFEST.txt"
PF_EMMC_BYTES=$sysfs_b
export PF_EMMC_BYTES
pf_write_manifest
assert_manifest '' '' "bytes only dropped"

clear_pass
canon "$sha_a" "$bytes_a" "$PF_P3/MANIFEST.txt"
cp "$PF_P3/MANIFEST.txt" "$WORK/kept.txt"
pf_write_manifest
grep -v '^gz_hashed_mtime=' "$PF_P3/MANIFEST.txt" > "$WORK/kept.cmp"
if ! cmp -s "$WORK/kept.txt" "$WORK/kept.cmp"; then
    fail "valid pair was not kept byte for byte"
fi
assert_manifest "$sha_a" "$bytes_a" "valid pair"

clear_pass
canon "$sha_a" "$over" "$PF_P3/MANIFEST.txt"
PF_EMMC_BYTES=$sysfs_b
export PF_EMMC_BYTES
pf_write_manifest
assert_manifest '' '' "oversize raw_bytes dropped"
if grep -F "$over" "$PF_P3/MANIFEST.txt" >/dev/null; then
    fail "oversize raw_bytes kept"
fi
if grep -F "$sysfs_b" "$PF_P3/MANIFEST.txt" >/dev/null; then
    fail "oversize raw_bytes replaced from sysfs"
fi

clear_pass
canon '' '' "$PF_P3/MANIFEST.txt"
printf 'raw_sha256=%s\nraw_bytes=%s\n' 'zz' "$bytes_a" >> "$PF_P3/MANIFEST.txt"
pf_write_manifest
assert_manifest '' '' "bad sha with bytes dropped"

clear_pass
rm -f "$PF_P3/MANIFEST.txt"
PF_PASS1_SHA=$sha_a
PF_EMMC_BYTES=$bytes_a
export PF_PASS1_SHA PF_EMMC_BYTES
pf_write_manifest
assert_manifest "$sha_a" "$bytes_a" "fresh pass 1"

canon "$sha_b" "$bytes_b" "$PF_P3/MANIFEST.txt"
PF_PASS1_SHA=$sha_a
PF_EMMC_BYTES=$bytes_a
export PF_PASS1_SHA PF_EMMC_BYTES
pf_write_manifest
assert_manifest "$sha_a" "$bytes_a" "pass 1 replaces pair"

canon "$sha_a" "$bytes_a" "$PF_P3/MANIFEST.txt"
PF_PASS1_SHA=$sha_b
PF_EMMC_BYTES=
export PF_PASS1_SHA PF_EMMC_BYTES
pf_write_manifest
assert_manifest "$sha_a" "$bytes_a" "pass 1 empty bytes keeps pair"
if grep -F "$sha_b" "$PF_P3/MANIFEST.txt" >/dev/null; then
    fail "pass 1 sha kept without a size"
fi

canon "$sha_a" "$bytes_a" "$PF_P3/MANIFEST.txt"
PF_PASS1_SHA=$sha_b
PF_EMMC_BYTES=$over
export PF_PASS1_SHA PF_EMMC_BYTES
pf_write_manifest
assert_manifest "$sha_a" "$bytes_a" "pass 1 oversize keeps pair"
if grep -F "$over" "$PF_P3/MANIFEST.txt" >/dev/null; then
    fail "pass 1 oversize bytes written"
fi

canon '' '' "$PF_P3/MANIFEST.txt"
printf 'raw_sha256=%s\n' "$sha_a" >> "$PF_P3/MANIFEST.txt"
PF_PASS1_SHA=$sha_b
PF_EMMC_BYTES=$over64
export PF_PASS1_SHA PF_EMMC_BYTES
pf_write_manifest
assert_manifest '' '' "pass 1 oversize omits lone sha"
if grep -F "$over64" "$PF_P3/MANIFEST.txt" >/dev/null; then
    fail "pass 1 over64 written"
fi

canon '' '' "$PF_P3/MANIFEST.txt"
PF_PASS1_SHA=$sha_b
PF_EMMC_BYTES=
export PF_PASS1_SHA PF_EMMC_BYTES
pf_write_manifest
assert_manifest '' '' "pass 1 empty bytes omits"

# New keys appear only when the backup inputs exist. The cases above have
# none of those inputs, so their exact compares stay the old lines.
printf 'boot0-raw\n' | gzip -c -n > "$PF_P3/boot0.bin.gz"
printf 'extcsd-bytes\n' > "$PF_P3/ext_csd.bin"
mkdir -p "$WORK/sys/block/mmcblk2/device"
printf 'goodman\n' > "$WORK/sys/block/mmcblk2/device/name"
PF_SYSFS=$WORK/sys
PF_EMMC_NAME=mmcblk2
export PF_SYSFS PF_EMMC_NAME
pf_manifest_lines "$sha_a" "$bytes_a" > "$WORK/lines.out"
_gh=$(sha256sum "$PF_P3/emmc-user.img.gz" | awk '{ print $1 }')
_gs=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d ' ')
_b0h=$(sha256sum "$PF_P3/boot0.bin.gz" | awk '{ print $1 }')
_b0s=$(wc -c < "$PF_P3/boot0.bin.gz" | tr -d ' ')
_eh=$(sha256sum "$PF_P3/ext_csd.bin" | awk '{ print $1 }')
_es=$(wc -c < "$PF_P3/ext_csd.bin" | tr -d ' ')
_rh=$(gzip -dc "$PF_P3/boot0.bin.gz" | sha256sum | awk '{ print $1 }')
_rn=$(gzip -dc "$PF_P3/boot0.bin.gz" | wc -c | tr -d ' ')
if ! grep -q "^${_gh}  ${_gs}  emmc-user.img.gz$" "$WORK/lines.out"; then
    fail "new keys dropped the user line"
fi
if ! grep -q "^${_b0h}  ${_b0s}  boot0.bin.gz$" "$WORK/lines.out"; then
    fail "new keys dropped boot0.bin.gz"
fi
if ! grep -q "^${_eh}  ${_es}  ext_csd.bin$" "$WORK/lines.out"; then
    fail "new keys dropped ext_csd.bin"
fi
if ! grep -q "^raw_sha256=${sha_a}$" "$WORK/lines.out"; then
    fail "new keys dropped raw_sha256"
fi
if ! grep -q "^raw_bytes=${bytes_a}$" "$WORK/lines.out"; then
    fail "new keys dropped raw_bytes"
fi
if ! grep -q "^ext_csd_sha256=${_eh}$" "$WORK/lines.out"; then
    fail "ext_csd_sha256"
fi
if ! grep -q "^boot0_raw_sha256=${_rh}$" "$WORK/lines.out"; then
    fail "boot0_raw_sha256"
fi
if ! grep -q "^boot0_raw_bytes=${_rn}$" "$WORK/lines.out"; then
    fail "boot0_raw_bytes"
fi
if ! grep -q '^emmc_name=goodman$' "$WORK/lines.out"; then
    fail "emmc_name"
fi
if [ -e "$PF_P3/.boot0.raw.tmp" ]; then
    fail "boot0 raw temp left behind"
fi
cp "$WORK/lines.out" "$PF_P3/MANIFEST.txt"
pf_write_manifest
_got=$(tr -d '\n' < "$PF_P1/firstboot/backup.done")
_now=$(sha256sum "$PF_P3/MANIFEST.txt" | awk '{ print $1 }')
if [ "$_got" != "$_now" ]; then
    fail "backup.done is not the manifest hash"
fi
if ! grep -q "^ext_csd_sha256=${_eh}$" "$PF_P3/MANIFEST.txt"; then
    fail "write_manifest dropped ext_csd_sha256"
fi
unset PF_EMMC_NAME
rm -f "$PF_P3/boot0.bin.gz" "$PF_P3/ext_csd.bin"
pf_manifest_lines "$sha_a" "$bytes_a" > "$WORK/lines.out"
if grep -E -q '^(emmc_name|ext_csd_sha256|boot0_raw_sha256|boot0_raw_bytes)=' \
    "$WORK/lines.out"; then
    fail "missing inputs still emitted a new key"
fi

printf '%s\n' "test_manifest_raw ok"
