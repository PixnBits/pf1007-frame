#!/bin/sh
# PF_EMMC_TARGET allowlist: only install and none.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

expect_bad_target() {
    _tgt=$1
    installer_cleanup 2>/dev/null || true
    installer_setup
    export PF_EMMC_TARGET=$_tgt
    set +e
    installer_run >"$T/out" 2>"$T/err"
    rc=$?
    set -e
    if [ "$rc" -eq 0 ]; then
        echo "PF_EMMC_TARGET=$_tgt was accepted" >&2
        exit 1
    fi
    if [ ! -f "$T/screen.txt" ] || ! grep -q E-04 "$T/screen.txt"; then
        echo "PF_EMMC_TARGET=$_tgt missing E-04" >&2
        cat "$T/screen.txt" 2>/dev/null || true
        cat "$T/err" >&2
        exit 1
    fi
}

expect_bad_target wipe
expect_bad_target foo
expect_bad_target install.sh

installer_cleanup
installer_setup
export PF_EMMC_TARGET=none
installer_run >/dev/null 2>"$T/err" || true
if [ ! -f "$T/p1/firstboot/backup.done" ]; then
    echo "target none did not complete backup" >&2
    cat "$T/err" >&2
    exit 1
fi

echo "test_emmc_target ok"
installer_cleanup
