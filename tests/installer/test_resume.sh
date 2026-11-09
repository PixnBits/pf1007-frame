#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

run_killed() {
    set +e
    installer_run >"$T/out" 2>"$T/err"
    rc=$?
    set -e
    printf '%s\n' "$rc"
}

assert_done() {
    if [ ! -f "$T/p1/firstboot/backup.done" ] || [ ! -f "$T/p1/firstboot/firmware.done" ]; then
        echo "assert_done failed T=$T" >&2
        ls -la "$T/p1/firstboot" >&2 || true
        echo '---err---' >&2
        cat "$T/err" >&2 || true
        echo '---log---' >&2
        cat "$PF_LOG" >&2 || true
        exit 1
    fi
    installer_emmc_unchanged
}

# R1 p3 kill then resume
echo R1 >&2
installer_setup
trap installer_cleanup EXIT
export PF_FAULT=p3:kill
run_killed >/dev/null
unset PF_FAULT
installer_run >/dev/null 2>"$T/err" || true
assert_done

echo R1ok >&2
# R2 pass1 kill
echo R2 >&2
installer_cleanup
installer_setup
export PF_FAULT=pass1:kill
run_killed >/dev/null
unset PF_FAULT
installer_run >/dev/null 2>"$T/err" || true
assert_done

echo R2ok >&2
# R3 pass2 kill (partial gz)
echo R3 >&2
installer_cleanup
installer_setup
export PF_FAULT=pass2:kill
run_killed >/dev/null
unset PF_FAULT
installer_run >/dev/null 2>"$T/err" || true
assert_done
[ ! -f "$T/p3/emmc-user.img.gz.partial" ]

echo R3ok >&2
# R4 MANIFEST then kill before backup.done
echo R4 >&2
installer_cleanup
installer_setup
export PF_FAULT=manifest:kill
run_killed >/dev/null
unset PF_FAULT
installer_run >/dev/null 2>"$T/err" || true
assert_done

echo R4ok >&2
# R5 backup.done present, firmware.done missing
echo R5 >&2
installer_cleanup
installer_setup
installer_run >/dev/null 2>"$T/err" || true
rm -f "$T/p1/firstboot/firmware.done"
rm -rf "$T/p1/firmware"
installer_run >/dev/null 2>"$T/err" || true
assert_done

echo R5ok >&2
# R6 half of firmware
echo R6 >&2
installer_cleanup
installer_setup
installer_run >/dev/null 2>"$T/err" || true
rm -f "$T/p1/firstboot/firmware.done"
rm -f "$T/p1/firmware/fw_patch_8800dc_u02h.bin"
installer_run >/dev/null 2>"$T/err" || true
assert_done
[ -f "$T/p1/firmware/fw_patch_8800dc_u02h.bin" ]

echo R6ok >&2
# R7 touch missing then reboot path
echo R7 >&2
installer_cleanup
installer_setup
export PF_TOUCH_FAIL=1
set +e
installer_run >/dev/null 2>"$T/err"
set -e
[ -f "$T/p1/firstboot/touch.reboot" ] || [ -f "$T/work/reboot" ]
unset PF_TOUCH_FAIL
installer_run >/dev/null 2>"$T/err" || true
assert_done

echo R7ok >&2
# R8 decision=notnow, rerun skips backup
echo R8 >&2
installer_cleanup
installer_setup
export PF_INSTALLER_DECISION=notnow
installer_run >/dev/null 2>"$T/err" || true
assert_done
[ "$(cat "$T/p1/firstboot/decision")" = notnow ]
h1=$(cat "$T/p1/firstboot/backup.done")
installer_run >/dev/null 2>"$T/err" || true
h2=$(cat "$T/p1/firstboot/backup.done")
[ "$h1" = "$h2" ]
installer_emmc_unchanged

echo R8ok >&2
# R9 tampered gz
echo R9 >&2
installer_cleanup
installer_setup
installer_run >/dev/null 2>"$T/err" || true
printf X | dd of="$T/p3/emmc-user.img.gz" bs=1 seek=10 conv=notrunc status=none
installer_run >/dev/null 2>"$T/err" || true
# first failure clears and redos; should succeed
assert_done

echo R9ok >&2
# Install stub refuses to write the eMMC.
installer_cleanup
installer_setup
export PF_INSTALLER_DECISION=install
installer_run >/dev/null 2>"$T/err" || true
if ! grep -q 'not available' "$T/screen.txt" "$T/err" "$PF_LOG" 2>/dev/null; then
    echo "install stub did not refuse" >&2
    cat "$T/err" >&2
    exit 1
fi
installer_emmc_unchanged

echo "test_resume ok"
