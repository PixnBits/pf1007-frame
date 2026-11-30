#!/bin/sh
# Shaped mmc lines stay informative inside the 16K/160/240/32 bounds.
# Unrelated early lines must not push them out. Addresses stay masked.
# A 161st driver candidate is still dropped. CR records stay rejected.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT

{
    _i=0
    while [ "$_i" -lt 170 ]; do
        printf 'clk: PFSEC_NOISE %s\n' "$_i"
        _i=$((_i + 1))
    done
    printf '%s\n' \
        '[    1.250000] sunxi-mmc abcde12.mmc: initialized, max. request size: 16384 KB' \
        '[    1.260000]  mmcblk0: p1 p2 p4' \
        '[    1.270000] mmcblk0: mmc0:beef CARD 29.7 GiB' \
        ' [    1.280000] mmc0: new high speed SDHC card at address beef' \
        '[    1.290000] mmc2: new high speed MMC card at address beef'
} > "$work/shape.txt"

pf_dmesg_select < "$work/shape.txt" > "$work/shape.out"
grep -q 'initialized, max. request size: 16384 KB' "$work/shape.out" \
    || fail "controller line was dropped"
grep -q 'p1 p2 p4' "$work/shape.out" || fail "partition line was dropped"
grep -q '29.7 GiB' "$work/shape.out" || fail "capacity was dropped"
grep -q 'high speed SDHC' "$work/shape.out" || fail "leading-space SD line was dropped"
grep -q 'high speed MMC' "$work/shape.out" || fail "mmc capacity line was dropped"
grep -q 'CARD' "$work/shape.out" || fail "card model was dropped"
if grep -E 'abcde12|beef|PFSEC_NOISE' "$work/shape.out"; then
    fail "address or free kernel text leaked"
fi
grep -q '\[addr\].mmc' "$work/shape.out" || fail "controller address was not masked"
grep -q 'mmc0:\[id\]' "$work/shape.out" || fail "card address was not masked"

{
    _i=0
    while [ "$_i" -lt 160 ]; do
        printf 'mmc0: serial: filler-%s\n' "$_i"
        _i=$((_i + 1))
    done
    printf '%s\n' 'mmc0: cap-visible'
} > "$work/cap.txt"
pf_dmesg_select < "$work/cap.txt" > "$work/cap.out"
if grep -q 'cap-visible' "$work/cap.out"; then
    fail "161st driver candidate was kept"
fi
if grep -q 'filler-' "$work/cap.out"; then
    fail "sensitive serial candidate was kept"
fi

# Raw cap still stops the read before a later driver line.
{
    printf '%s\n' 'mmc0: near-kept'
    python3 -c 'print("Q"*20000, end="")'
    printf '\n%s\n' 'mmc0: PFSEC_FAR'
} > "$work/far.txt"
pf_dmesg_select < "$work/far.txt" > "$work/far.out"
grep -q 'near-kept' "$work/far.out" || fail "byte budget dropped the first line"
if grep -q 'PFSEC_FAR' "$work/far.out"; then
    fail "raw 16K cap did not stop the read"
fi

# CR still rejects the record. Encoded newline inside the record does too.
printf '[    1.0] mmc0: cr-line\rPFSEC_CR\n' > "$work/cr.txt"
pf_dmesg_select < "$work/cr.txt" > "$work/cr.out"
if grep -q 'PFSEC_CR' "$work/cr.out"; then
    fail "CR record was accepted"
fi
if grep -q 'cr-line' "$work/cr.out"; then
    fail "CR record kept its prefix"
fi

# Empty selection is an explicit token, not a blank hole, when the report asks.
export PF_WORK=$work
export PF_REPORT_PERSIST=unavailable
export PF_FW_STATUS=
export PF_EMMC_BYTES=
export PF_SD_BYTES=
unset PF_DMESG || true
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/markers.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/report.sh"
export PF_INSTALLER_TEST=1
export PF_P4=$work/p4
mkdir -p "$PF_P4"
PF_REPORT=$work/p4/pf1007-report.txt
export PF_REPORT
export PF_DMESG=$work/empty.txt
: > "$PF_DMESG"
pf_report_write E-04
grep -q 'emmc_size=unknown' "$PF_REPORT" || fail "emmc_size was not unknown"
grep -q 'sd_size=unknown' "$PF_REPORT" || fail "sd_size was not unknown"
grep -q 'firmware_status=unavailable' "$PF_REPORT" || fail "firmware_status was blank"
grep -q 'report_persist=unavailable' "$PF_REPORT" || fail "persist was not unavailable"
awk '
    $0 == "dmesg:" { getline; print; exit }
' "$PF_REPORT" | grep -qx 'unavailable' || fail "empty dmesg was not unavailable"

echo "test_diag_mmc_shape ok"
