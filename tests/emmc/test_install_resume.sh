#!/bin/sh
# Kill at each of steps 2..8 and resume. Step 2 does not touch the eMMC.
# A kill once zeroing has started, and before the step-5 head write, leaves
# no eGON at offset 8196.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

_n=2
while [ "$_n" -le 8 ]; do
    emmc_prepare
    export PF_FAULT="install:kill$_n"
    set +e
    emmc_apply
    _rc=$?
    set -e
    if [ "$_rc" -ne 137 ]; then
        emmc_fail "kill$_n rc $_rc"
    fi
    if [ "$_n" -eq 2 ]; then
        if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
            emmc_fail "kill2 changed the user image"
        fi
        emmc_has_egon || emmc_fail "kill2 cleared stock eGON"
    fi
    if [ "$_n" -eq 3 ] || [ "$_n" -eq 4 ] || [ "$_n" -eq 5 ]; then
        if emmc_has_egon; then
            emmc_fail "kill$_n left eGON at 8 KiB"
        fi
    fi
    unset PF_FAULT
    : > "$PF_LOG"
    : > "$PF_SCREEN"
    set +e
    emmc_apply
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        emmc_fail "resume $_n rc $_rc"
    fi
    if ! grep -q 'E-24' "$PF_LOG"; then
        emmc_fail "resume $_n did not log E-24"
    fi
    if [ "$_n" -ge 4 ]; then
        if grep -q 'progress install 3 zero' "$PF_LOG"; then
            emmc_fail "resume $_n repeated zero"
        fi
    fi
    if [ "$_n" -ge 3 ]; then
        if grep -q 'progress install 2 stage' "$PF_LOG"; then
            emmc_fail "resume $_n restaged with work images present"
        fi
    fi
    emmc_assert_layout uboot
    _n=$((_n + 1))
done

# A reboot drops PF_WORK. Stage again, and keep the step 3 markers.
emmc_prepare
export PF_FAULT=install:kill4
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "wipe kill4 rc $_rc"
fi
[ -f "$T/p1/firstboot/install.step3.done" ] || emmc_fail "wipe kill4 lost step 3"
if ! grep -q '^serial=0x2ae2b418$' "$T/p1/firstboot/install.identity"; then
    emmc_fail "kill4 identity serial"
fi
_step3=$(cat "$T/p1/firstboot/install.step3.done")
rm -rf "$PF_WORK"
mkdir -p "$PF_WORK"
unset PF_FAULT
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "wipe resume rc $_rc"
fi
[ -f "$T/p1/firstboot/install.step3.done" ] || emmc_fail "wipe resume lost step 3"
if [ "$(cat "$T/p1/firstboot/install.step3.done")" != "$_step3" ]; then
    emmc_fail "wipe resume rewrote step 3"
fi
if grep -q 'progress install 3 zero' "$PF_LOG"; then
    emmc_fail "wipe resume repeated zero"
fi
if ! grep -q 'progress install 2 stage' "$PF_LOG"; then
    emmc_fail "wipe resume did not stage"
fi
emmc_assert_layout uboot

# Step 2 is done and step 3 has not started. Dropping the work images
# clears step 2 and stages again.
emmc_prepare
emmc_source
pf_emmc_step_zero() {
    exit 137
}
set +e
(
    target_apply
) >"$T/apply.out" 2>"$T/apply.err"
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "wipe after step 2 rc $_rc"
fi
if [ ! -f "$T/p1/firstboot/install.step2.done" ]; then
    emmc_fail "wipe after step 2 has no step 2 marker"
fi
if [ -f "$T/p1/firstboot/install.step3.started" ] \
    || [ -f "$T/p1/firstboot/install.step3.done" ]; then
    emmc_fail "wipe after step 2 started step 3"
fi
if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
    emmc_fail "wipe after step 2 wrote the user image"
fi
emmc_has_egon || emmc_fail "wipe after step 2 cleared stock eGON"
# The done token is sha256 of the step number, so a rewrite has the same
# bytes. Staging logs progress only when that marker was cleared first.
rm -rf "$PF_WORK"
mkdir -p "$PF_WORK"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "wipe after step 2 resume rc $_rc"
fi
if ! grep -q 'progress install 2 stage' "$PF_LOG"; then
    emmc_fail "wipe after step 2 resume did not stage"
fi
if [ ! -f "$T/p1/firstboot/install.step2.done" ]; then
    emmc_fail "wipe after step 2 resume did not rewrite step 2"
fi
emmc_assert_layout uboot

# Step 2 recorded the work-image hashes. A later change is not written.
flip_last() {
    python3 -c 'import sys
p = sys.argv[1]
b = bytearray(open(p, "rb").read())
b[-1] ^= 0xFF
open(p, "wb").write(b)
' "$1"
}

emmc_prepare
emmc_source
pf_emmc_step_zero() {
    exit 137
}
set +e
(
    target_apply
) >"$T/apply.out" 2>"$T/apply.err"
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "alter after step 2 rc $_rc"
fi
if [ ! -f "$T/p1/install/work-images.sha256" ]; then
    emmc_fail "alter after step 2 recorded no work hashes"
fi
flip_last "$PF_WORK/pfboot.ext4.img"
rm -f "$PF_REPORT"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "altered pfboot apply returned 0"
fi
if ! grep -q '^error=E-21.05$' "$PF_REPORT"; then
    emmc_fail "altered pfboot want E-21.05"
fi
if ! grep -q '^why=staged image$' "$PF_REPORT"; then
    emmc_fail "altered pfboot why"
fi
if [ -f "$T/p1/firstboot/install.step4.done" ]; then
    emmc_fail "altered pfboot finished step 4"
fi
python3 -c 'import sys
b = open(sys.argv[1], "rb").read()
off = 32768 * 512
if any(b[off:off + 1024]):
    sys.exit("p1 written")
' "$T/emmc.img" || emmc_fail "altered pfboot wrote p1"

emmc_prepare
emmc_source
pf_emmc_step_zero() {
    exit 137
}
set +e
(
    target_apply
) >"$T/apply.out" 2>"$T/apply.err"
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "alter pfdata rc $_rc"
fi
flip_last "$PF_WORK/pfdata.ext4.img"
rm -f "$PF_REPORT"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "altered pfdata apply returned 0"
fi
if ! grep -q '^error=E-21.05$' "$PF_REPORT"; then
    emmc_fail "altered pfdata want E-21.05"
fi
if [ -f "$T/p1/firstboot/install.step4.done" ]; then
    emmc_fail "altered pfdata finished step 4"
fi

# After step 4 the same change is a readback failure, not a new stage.
emmc_prepare
export PF_FAULT=install:kill5
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "alter before readback kill5 rc $_rc"
fi
if [ ! -f "$T/p1/firstboot/install.step4.done" ]; then
    emmc_fail "alter before readback lost step 4"
fi
flip_last "$PF_WORK/pfboot.ext4.img"
unset PF_FAULT
rm -f "$PF_REPORT"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "altered image readback returned 0"
fi
if ! grep -q '^error=E-22.02$' "$PF_REPORT"; then
    emmc_fail "altered image readback want E-22.02"
fi
if [ -f "$T/p1/firstboot/install.done" ]; then
    emmc_fail "altered image readback wrote install.done"
fi

# The recorded hash is checked even when the work image still matches the eMMC.
emmc_prepare
export PF_FAULT=install:kill5
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 137 ]; then
    emmc_fail "wrong record kill5 rc $_rc"
fi
awk '$2=="pfboot.ext4.img" { $1="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" }
    { print }' "$T/p1/install/work-images.sha256" > "$T/work-images.tmp"
mv "$T/work-images.tmp" "$T/p1/install/work-images.sha256"
unset PF_FAULT
rm -f "$PF_REPORT"
: > "$PF_LOG"
: > "$PF_SCREEN"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -eq 0 ]; then
    emmc_fail "wrong record readback returned 0"
fi
if ! grep -q '^error=E-22.02$' "$PF_REPORT"; then
    emmc_fail "wrong record readback want E-22.02"
fi

echo "test_install_resume ok"
