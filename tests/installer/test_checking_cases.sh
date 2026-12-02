#!/bin/sh
# Scripted consent cases and a host tap-latency sample.
# The host number is not a frame measurement.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
BIN=$ROOT/out/bin/pf1007-installer-screens
SS=$ROOT/out/host/streamstat
if [ -n "${PF_CHECK_TIMING:-}" ]; then
    NOTE=$PF_CHECK_TIMING
    mkdir -p "$(dirname "$NOTE")"
else
    NOTE=$(mktemp "${TMPDIR:-/tmp}/pf-check-timing.XXXXXX")
    pf_tmp_register "$NOTE"
fi

if [ ! -x "$BIN" ]; then
    printf '%s\n' "missing $BIN" >&2
    exit 1
fi
if [ ! -x "$SS" ]; then
    make -C "$ROOT" out/host/streamstat >/dev/null
fi

export PF_CHECK_TIMING=$NOTE
"$BIN" --check-cases

lag_of() {
    timeout 20 "$BIN" --check-lag | awk '/^lag_ms / { print $2; exit }'
}

stop_group() {
    _sg=$1
    [ -n "${_sg:-}" ] || return 0
    kill -TERM -"$_sg" 2>/dev/null || true
    kill -TERM "$_sg" 2>/dev/null || true
}

idle=$(lag_of)
[ -n "${idle:-}" ] || {
    printf '%s\n' "test_checking_cases: idle lag missing" >&2
    exit 1
}
busy=$(mktemp -d "${TMPDIR:-/tmp}/pf-lagjob.XXXXXX")
pf_tmp_register "$busy"
setsid nice -n 10 sh -c 'while :; do :; done' >/dev/null 2>&1 &
busy_pid=$!
setsid sh -c 'dd if=/dev/zero bs=1048576 count=32 2>/dev/null | nice -n 10 gzip -c | nice -n 10 "$1" -p "$2" -o /dev/null' \
    sh "$SS" "$busy/p" >/dev/null 2>&1 &
pipe_pid=$!
sleep 0.2
loaded=$(lag_of)
stop_group "$busy_pid"
stop_group "$pipe_pid"
wait "$busy_pid" 2>/dev/null || true
wait "$pipe_pid" 2>/dev/null || true
rm -rf "$busy"
[ -n "${loaded:-}" ] || {
    printf '%s\n' "test_checking_cases: loaded lag missing" >&2
    exit 1
}
# Test-mode touch load does not probe the controller. Time a short loop
# idle and beside a niced spinner. The real 15 second probe is not run here.
touch_ns() {
    _t0=$(date +%s%N)
    _n=0
    while [ "$_n" -lt 30 ]; do
        pf_touch_load || return 1
        _n=$((_n + 1))
    done
    _t1=$(date +%s%N)
    printf '%s\n' $((_t1 - _t0))
}
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/touch.sh"
export PF_INSTALLER_TEST=1
busy=$(mktemp -d "${TMPDIR:-/tmp}/pf-touchjob.XXXXXX")
pf_tmp_register "$busy"
export PF_FIRMWARE_DEST=$busy
mkdir -p "$busy/silead"
export PF_TOUCH_NODE=$busy/ev
idle_touch=$(touch_ns) || {
    printf '%s\n' "test_checking_cases: touch loop failed" >&2
    exit 1
}
setsid nice -n 19 sh -c 'while :; do :; done' >/dev/null 2>&1 &
touch_busy=$!
sleep 0.1
loaded_touch=$(touch_ns) || {
    kill -TERM -"$touch_busy" 2>/dev/null || true
    kill -TERM "$touch_busy" 2>/dev/null || true
    wait "$touch_busy" 2>/dev/null || true
    printf '%s\n' "test_checking_cases: loaded touch loop failed" >&2
    exit 1
}
kill -TERM -"$touch_busy" 2>/dev/null || true
kill -TERM "$touch_busy" 2>/dev/null || true
wait "$touch_busy" 2>/dev/null || true
if [ "$loaded_touch" -gt $((idle_touch * 10 + 50000000)) ]; then
    printf '%s\n' "test_checking_cases: touch loop stalled idle=$idle_touch loaded=$loaded_touch" >&2
    exit 1
fi
rm -rf "$busy"
{
    printf 'host lag_ms idle %s\n' "$idle"
    printf 'host lag_ms with niced streamstat|gzip %s\n' "$loaded"
    printf 'host touch_load_ns idle %s\n' "$idle_touch"
    printf 'host touch_load_ns with nice-19 spinner %s\n' "$loaded_touch"
    printf '%s\n' 'host cannot measure card fsync, fbdev, silead, the 15s touch probe, or the 716s device budget'
} >> "$NOTE"
printf '%s\n' "test_checking_cases ok idle=$idle loaded=$loaded touch_ns=$idle_touch loaded_touch=$loaded_touch"
