#!/bin/sh
# Scripted consent cases and a host tap-latency sample.
# The host number is not a frame measurement.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
BIN=$ROOT/out/bin/pf1007-installer-screens
SS=$ROOT/out/host/streamstat
NOTE=${PF_CHECK_TIMING:-/home/pixnbits/projects/lgb-reviews/pre64/r3/timing.txt}
mkdir -p "$(dirname "$NOTE")" /home/pixnbits/projects/lgb-reviews/tmp/q

if [ ! -x "$BIN" ]; then
    printf '%s\n' "missing $BIN" >&2
    exit 1
fi
if [ ! -x "$SS" ]; then
    make -C "$ROOT" out/host/streamstat >/dev/null
fi

export TMPDIR=/home/pixnbits/projects/lgb-reviews/tmp/q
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
busy=$(mktemp -d /tmp/pf-lagjob.XXXXXX)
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
{
    printf 'host lag_ms idle %s\n' "$idle"
    printf 'host lag_ms with niced streamstat|gzip %s\n' "$loaded"
    printf '%s\n' 'host cannot measure card fsync, fbdev, silead, or the 716s device budget'
} >> "$NOTE"
printf '%s\n' "test_checking_cases ok idle=$idle loaded=$loaded"
