#!/bin/sh
# Fake sysfs for the LRADC light commands. No hardware.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
SCRIPT=$ROOT/tools/dev/pf-hw-test.sh
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
tmp=$(mktemp -d)
pf_tmp_register "$tmp"

if command -v busybox >/dev/null 2>&1; then
    run_hw() { busybox ash "$SCRIPT" "$@"; }
else
    run_hw() { sh "$SCRIPT" "$@"; }
fi

fail() {
    echo "pf-hw-test: $*" >&2
    exit 1
}

new_sys() {
    sys=$tmp/sys
    rm -rf "$sys"
    mkdir -p "$sys/bus/iio/devices" "$sys/class/backlight/panel"
    printf '4\n' > "$sys/class/backlight/panel/brightness"
    printf '10\n' > "$sys/class/backlight/panel/max_brightness"
    PF_SYSFS=$sys
    PF_BACKLIGHT_DIR=$sys/class/backlight/panel
    export PF_SYSFS PF_BACKLIGHT_DIR
}

add_dev() {
    name=$1
    devname=$2
    raw=$3
    mkdir -p "$sys/bus/iio/devices/$name"
    printf '%s\n' "$devname" > "$sys/bus/iio/devices/$name/name"
    if [ -n "$raw" ]; then
        printf '%s\n' "$raw" > "$sys/bus/iio/devices/$name/in_voltage0_raw"
    fi
}

new_sys
add_dev iio:device1 pf1007-lradc-light 7
out=$(run_hw light)
[ "$out" = "light raw=7" ] || fail "single device: $out"

new_sys
add_dev iio:device0 pf1007-lradc-light2 11
set +e
run_hw light >"$tmp/near.out" 2>"$tmp/near.err"
rc=$?
set -e
[ "$rc" -eq 2 ] || fail "near-miss exit $rc"
grep -q 'no pf1007-lradc-light device' "$tmp/near.err" || fail "near-miss message"

new_sys
add_dev iio:device0 pf1007-lradc-light2 11
add_dev iio:device4 pf1007-lradc-light 42
add_dev iio:device2 not-the-sensor 9
out=$(run_hw light)
[ "$out" = "light raw=42" ] || fail "two devices: $out"

new_sys
add_dev iio:device5 pf1007-lradc-light 9
add_dev iio:device1 pf1007-lradc-light 42
out=$(run_hw light)
[ "$out" = "light raw=42" ] || fail "lowest index: $out"

new_sys
add_dev iio:device0 pf1007-lradc-light 64
set +e
run_hw light >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 4 ] || fail "raw 64 exit $rc"
grep -q 'out of range' "$tmp/o.err" || fail "raw 64 message"

printf 'zz\n' > "$sys/bus/iio/devices/iio:device0/in_voltage0_raw"
set +e
run_hw light >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 3 ] || fail "non-numeric exit $rc"
grep -q 'unreadable' "$tmp/o.err" || fail "non-numeric message"

rm -f "$sys/bus/iio/devices/iio:device0/in_voltage0_raw"
set +e
run_hw light >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 3 ] || fail "missing raw exit $rc"

new_sys
start=$(date +%s%N)
out=$(run_hw light-watch 1 1)
end=$(date +%s%N)
[ "$out" = "t=0 raw=? backlight=4/10" ] || fail "watch empty: $out"
python3 -c 'import sys; raise SystemExit(0 if int(sys.argv[2])-int(sys.argv[1]) < 500000000 else 1)' \
    "$start" "$end" || fail "light-watch 1 slept"

add_dev iio:device3 pf1007-lradc-light 51
out=$(run_hw light-watch 1 1)
[ "$out" = "t=0 raw=51 backlight=4/10" ] || fail "watch: $out"
lines=$(printf '%s\n' "$out" | wc -l | tr -d ' ')
[ "$lines" = 1 ] || fail "watch lines $lines"

set +e
run_hw light-watch 0 >/dev/null 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 1 ] || fail "seconds 0 exit $rc"
set +e
run_hw light-watch 1 11 >/dev/null 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 1 ] || fail "interval 11 exit $rc"

# tone, diag, and amp are not commands in this tree.
for cmd in tone diag amp; do
    if grep -E -q "^[[:space:]]*${cmd}\\)" "$SCRIPT"; then
        fail "command present: $cmd"
    fi
    set +e
    run_hw "$cmd" >"$tmp/o.out" 2>"$tmp/o.err"
    rc=$?
    set -e
    [ "$rc" -ne 0 ] || fail "$cmd exited 0"
done
if grep -F -e 'pf1007-snd' -e 'PF_SND_BIN' "$SCRIPT" >/dev/null; then
    fail "sound helper referenced"
fi

echo "test_pf_hw_test ok"
