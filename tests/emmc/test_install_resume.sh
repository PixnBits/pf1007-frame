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

echo "test_install_resume ok"
