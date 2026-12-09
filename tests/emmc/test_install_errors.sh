#!/bin/sh
# Write-path errors. A bad manifest or an unknown layout must not write.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

SENTENCE="The internal storage was partly changed. Your frame still starts from this card, and your original-software backup on this card is safe. Leave the card in and report the problem."
UNCHANGED="The internal storage was not changed (eMMC unchanged). Your frame still starts from this card, and your original-software backup on this card is safe. Leave the card in and report the problem."

expect_e20_common() {
    _name=$1
    set +e
    emmc_apply
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        emmc_fail "$_name apply returned 0"
    fi
    if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
        emmc_fail "$_name wrote the user image"
    fi
    if ! grep -q 'E-20' "$PF_SCREEN" "$PF_LOG"; then
        emmc_fail "$_name missing E-20"
    fi
    if grep -q 'install target is not available in this build' "$PF_LOG" "$T/apply.err"; then
        emmc_fail "$_name stayed on the stub"
    fi
    [ ! -f "$T/p1/firstboot/install.done" ] || emmc_fail "$_name wrote install.done"
    if ! grep -q '^emmc_name=goodman$' "$PF_REPORT"; then
        emmc_fail "$_name report emmc_name"
    fi
}

expect_e20_unchanged() {
    _name=$1
    expect_e20_common "$_name"
    if ! grep -F -q "eMMC unchanged" "$PF_SCREEN"; then
        emmc_fail "$_name screen missing eMMC unchanged"
    fi
    if grep -F -q "$SENTENCE" "$PF_SCREEN"; then
        emmc_fail "$_name used PARTLY before a write"
    fi
}

expect_e20_partly() {
    _name=$1
    expect_e20_common "$_name"
    if ! grep -F -q "$SENTENCE" "$PF_SCREEN"; then
        emmc_fail "$_name screen"
    fi
    if grep -F -q "eMMC unchanged" "$PF_SCREEN"; then
        emmc_fail "$_name used unchanged after a write marker"
    fi
}

# Unknown layout: 55aa, no eGON, foreign disk id, and a progress marker.
# A step-3 marker means a previous boot already started a user-area write.
emmc_prepare
dd if=/dev/zero of="$T/emmc.img" bs=1 seek=8196 count=8 conv=notrunc status=none
printf '\021\021\021\021' | dd of="$T/emmc.img" bs=1 seek=440 conv=notrunc status=none
printf 'started\n' > "$T/p1/firstboot/install.step3.started"
EMMC_SHA=$(emmc_sha_now)
export EMMC_SHA
expect_e20_partly "unknown layout"

# Blank image, no marker, is not stock and not ours.
emmc_prepare
rm -f "$T/emmc.img"
truncate -s 536870912 "$T/emmc.img"
EMMC_SHA=$(emmc_sha_now)
export EMMC_SHA
expect_e20_unchanged "blank layout"

# Gzip bytes change, mtime restored so the later-boot shortcut would pass.
emmc_prepare
emmc_source
printf X | dd of="$T/p3/emmc-user.img.gz" bs=1 seek=20 conv=notrunc status=none
_mt=$(awk -F= '$1=="gz_hashed_mtime" { print $2; exit }' "$T/p3/MANIFEST.txt")
touch -d "@$_mt" "$T/p3/emmc-user.img.gz"
if ! pf_marker_verify_backup; then
    emmc_fail "mtime shortcut did not pass; the write path would not be proving anything"
fi
: > "$PF_LOG"
: > "$PF_SCREEN"
expect_e20_unchanged "corrupt gzip"

# Missing raw pair. Rewrite backup.done so the shortcut still matches.
emmc_prepare
grep -v -E '^(raw_sha256|raw_bytes)=' "$T/p3/MANIFEST.txt" > "$T/man.tmp"
mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
sha256sum "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
expect_e20_unchanged "missing raw pair"

# Missing boot0.gz.
emmc_prepare
rm -f "$T/p3/boot0.bin.gz"
expect_e20_unchanged "missing boot0.gz"
if ! grep -q '^error=E-20.06$' "$PF_REPORT"; then
    emmc_fail "boot0.gz report missing subcode"
fi

# Verify cap 0 fails after a good verify and does not write.
emmc_prepare
export PF_EMMC_VERIFY_CAP_S=0
expect_e20_unchanged "verify cap"
if ! grep -q 'FAIL why=verify cap' "$PF_LOG"; then
    emmc_fail "verify cap log missing why"
fi
if ! grep -q '^why=verify cap$' "$PF_REPORT"; then
    emmc_fail "verify cap report missing why"
fi
if ! grep -q '^error=E-20.04$' "$PF_REPORT"; then
    emmc_fail "verify cap report missing subcode"
fi
if ! grep -q 'E-20.04' "$PF_SCREEN"; then
    emmc_fail "verify cap screen missing subcode"
fi
unset PF_EMMC_VERIFY_CAP_S

# Cheap preflight delay is not verify work. CAP_S=2 still passes.
# Verify is stubbed so the cap sees only that window, not gzip of the fixture.
emmc_prepare
emmc_source
pf_preflight_cheap() { sleep 3; return 0; }
pf_install_full_verify() { return 0; }
export PF_EMMC_VERIFY_CAP_S=2
EMMC_SHA=$(emmc_sha_now)
export EMMC_SHA
set +e
(
    target_apply
) >"$T/apply.out" 2>"$T/apply.err"
_rc=$?
set -e
if grep -q 'FAIL why=verify cap' "$PF_LOG"; then
    emmc_fail "cheap delay counted as verify cap"
fi
if [ "$_rc" -ne 0 ]; then
    emmc_fail "cheap delay blocked apply rc $_rc"
fi
unset PF_EMMC_VERIFY_CAP_S

# Unset cap scales with the documented raw rate. 15.6 GiB needs more than 600 s.
emmc_prepare
emmc_source
unset PF_EMMC_VERIFY_CAP_S
printf 'raw_bytes=15634268160\n' > "$T/p3/MANIFEST.txt"
_cap=$(pf_emmc_verify_cap_s) || _cap=
case $_cap in
    ''|*[!0-9]*) emmc_fail "size cap not numeric [$_cap]" ;;
esac
if [ "$_cap" -lt 800 ] || [ "$_cap" -gt 1800 ]; then
    emmc_fail "size cap $_cap not in 800..1800"
fi

# Sysfs device/name is the manufacturer string the report should print.
emmc_prepare
emmc_source
_got=$(pf_emmc_manuf_read) || _got=
if [ "$_got" != goodman ]; then
    emmc_fail "manuf [$_got]"
fi

# Identity name does not match the live sysfs name. The production writer
# omits emmc_name; a present wrong value must still fail.
emmc_prepare
grep -v '^emmc_name=' "$T/p3/MANIFEST.txt" > "$T/man.tmp"
printf 'emmc_name=other\n' >> "$T/man.tmp"
mv "$T/man.tmp" "$T/p3/MANIFEST.txt"
sha256sum "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
expect_e20_unchanged "identity"
if ! grep -q '^error=E-20.07$' "$PF_REPORT"; then
    emmc_fail "identity report missing subcode"
fi

# E-21: every write attempt fails. No later step.
emmc_prepare
export PF_FAULT=emmc:ioerr
printf '%s\n' 'wifi mac 02:11:22:33:44:55' 'psk=not-a-real-secret' > "$PF_LOG"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "ioerr returned 0"
fi
if ! grep -q 'E-21.04' "$PF_SCREEN" "$PF_LOG"; then
    emmc_fail "ioerr missing E-21.04"
fi
if ! grep -F -q "$SENTENCE" "$PF_SCREEN"; then
    emmc_fail "ioerr screen"
fi
[ ! -f "$T/p1/firstboot/install.done" ] || emmc_fail "ioerr wrote install.done"
[ ! -f "$T/boot0-sim.ran" ] || emmc_fail "ioerr ran boot0"
if ! grep -q '\[mac\]' "$PF_REPORT"; then
    emmc_fail "report missing [mac]"
fi
if ! grep -q 'psk=\[secret\]' "$PF_REPORT"; then
    emmc_fail "report missing [secret]"
fi
if grep -q '02:11:22:33:44:55' "$PF_REPORT"; then
    emmc_fail "report kept the mac"
fi
if grep -q '/home/' "$PF_REPORT"; then
    emmc_fail "report contains a home path"
fi
unset PF_FAULT

# E-22: readback mismatch stops. boot0 and install.done stay untouched.
emmc_prepare
export PF_FAULT=readback:corrupt
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "readback returned 0"
fi
if ! grep -q 'E-22.02' "$PF_SCREEN" "$PF_LOG"; then
    emmc_fail "readback missing E-22.02"
fi
if ! grep -F -q "$SENTENCE" "$PF_SCREEN"; then
    emmc_fail "readback screen"
fi
[ ! -f "$T/p1/firstboot/install.done" ] || emmc_fail "readback wrote install.done"
[ ! -f "$T/boot0-sim.ran" ] || emmc_fail "readback ran boot0"
if grep -q 'progress install 7' "$PF_LOG"; then
    emmc_fail "readback continued to boot0"
fi
unset PF_FAULT

# E-23: no BROM SD-first proof, so the sim is not called.
emmc_prepare
unset PF_BROM_SD_FIRST
rm -f "$T/p1/firstboot/brom-sd-first"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "boot0 proof returned 0"
fi
if ! grep -q 'E-23.01' "$PF_SCREEN" "$PF_LOG"; then
    emmc_fail "boot0 proof missing E-23.01"
fi
if ! grep -F -q "$SENTENCE" "$PF_SCREEN"; then
    emmc_fail "boot0 proof screen"
fi
[ ! -f "$T/boot0-sim.ran" ] || emmc_fail "proof called the sim"
python3 -c 'import sys
b=open(sys.argv[1],"rb").read()
if any(x != 0xA5 for x in b):
    sys.exit("boot0")
' "$T/boot0.bin" || emmc_fail "E-23 wrote boot0"
[ ! -f "$T/p1/firstboot/install.done" ] || emmc_fail "E-23 wrote install.done"
[ ! -f "$PF_P4/uboot.env" ] || emmc_fail "E-23 wrote the SD env"

# After steps 1-6, a swapped staged pin is E-23 and does not request.
emmc_prepare
export PF_FAULT=install:kill6
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "kill6 rc $_rc"
fi
unset PF_FAULT
dd if=/dev/zero of="$T/p1/install/boot0.sha256" bs=1 count=32 status=none
rm -f "$PF_P4/uboot.env" "$T/boot0-sim.ran"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "swapped pin after kill6 returned 0"
fi
if ! grep -q 'E-23' "$PF_SCREEN" "$PF_LOG"; then
    emmc_fail "swapped pin after kill6 missing E-23"
fi
[ ! -f "$PF_P4/uboot.env" ] || emmc_fail "swapped pin wrote the SD env"
[ ! -f "$T/boot0-sim.ran" ] || emmc_fail "swapped pin ran the sim"
[ ! -f "$T/p1/firstboot/install.done" ] || emmc_fail "swapped pin wrote install.done"
printf '%s\n' "ok swapped pin after kill6"

echo "test_install_errors ok"
