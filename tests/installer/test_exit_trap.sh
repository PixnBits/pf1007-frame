#!/bin/sh
# Unhandled failures must still show an E-code via the EXIT trap.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build

expect_trap() {
    _code=$1
    _fault=$2
    installer_cleanup 2>/dev/null || true
    installer_setup
    export PF_FAULT=$_fault
    set +e
    installer_run >"$T/out" 2>"$T/err"
    set -e
    if [ ! -f "$T/screen.txt" ]; then
        echo "$_fault missing screen" >&2
        cat "$T/err" >&2
        exit 1
    fi
    if ! grep -q "$_code" "$T/screen.txt"; then
        echo "$_fault: $_code not on screen" >&2
        cat "$T/screen.txt" >&2
        cat "$T/err" >&2
        exit 1
    fi
    if [ ! -f "$PF_REPORT" ]; then
        echo "$_fault missing report" >&2
        exit 1
    fi
    if ! grep -q "^error=${_code}$" "$PF_REPORT"; then
        echo "$_fault: report is not $_code" >&2
        cat "$PF_REPORT" >&2
        exit 1
    fi
    if [ "$_fault" = gzip:enospc ]; then
        if ! grep -q '^trap_rc=[1-9]' "$PF_REPORT"; then
            echo "$_fault: missing trap_rc" >&2
            cat "$PF_REPORT" >&2
            exit 1
        fi
        if ! grep -q '^trap_fn=.' "$PF_REPORT"; then
            echo "$_fault: missing trap_fn" >&2
            cat "$PF_REPORT" >&2
            exit 1
        fi
        if ! grep -q 'unexpected exit step=' "$T/err" "$PF_LOG" 2>/dev/null; then
            echo "$_fault: missing unexpected-exit breadcrumb on tty/log" >&2
            cat "$T/err" >&2
            exit 1
        fi
    fi
    installer_emmc_unchanged
}

expect_trap E-07 gzip:enospc
expect_trap E-18 mkfs:fail
expect_trap E-07 p3mount:fail

echo "test_exit_trap ok"
installer_cleanup
