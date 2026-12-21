#!/bin/sh
# Fake sysfs and a stub pf1007-snd. No hardware.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
SCRIPT=$ROOT/tools/dev/pf-hw-test.sh
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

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

cat > "$tmp/snd" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$PF_CALL_LOG"
if [ "${PF_FAIL_CMD:-}" = "$1" ]; then
    exit "${PF_FAIL_RC:-9}"
fi
exit 0
EOF
chmod 755 "$tmp/snd"
PF_SND_BIN=$tmp/snd
export PF_SND_BIN

: > "$tmp/calls"
PF_CALL_LOG=$tmp/calls PF_FAIL_CMD=tone PF_FAIL_RC=9
export PF_CALL_LOG PF_FAIL_CMD PF_FAIL_RC
set +e
run_hw tone 440 1000 10 >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 9 ] || fail "tone failure exit $rc"
printf '%s\n' "speaker" "tone 440 1000 10" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || {
    echo "tone failure call order:" >&2
    cat "$tmp/calls" >&2
    fail "order"
}

: > "$tmp/calls"
PF_FAIL_CMD=speaker PF_FAIL_RC=3
export PF_FAIL_CMD PF_FAIL_RC
set +e
run_hw tone >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 3 ] || fail "speaker failure exit $rc"
printf '%s\n' "speaker" "tone" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || {
    echo "speaker failure call order:" >&2
    cat "$tmp/calls" >&2
    fail "order"
}

unset PF_FAIL_CMD PF_FAIL_RC
: > "$tmp/calls"
run_hw tone 330 200 5 >/dev/null
printf '%s\n' "speaker" "tone 330 200 5" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || fail "success order"

: > "$tmp/calls"
out=$(run_hw diag 1)
printf '%s\n' "speaker" "tone 1000 1000 10 --keep-route" \
    "tone 1000 1000 10 --hardstop --keep-route" "silence 3000" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || {
    echo "diag call order:" >&2
    cat "$tmp/calls" >&2
    fail "diag order"
}
printf '%s\n' "$out" | grep -q 'PLAY 1/1' || fail "diag play line: $out"
printf '%s\n' "$out" | grep -q '0 of 1 with a crackle at the end' || fail "diag pass text"
printf '%s\n' "$out" | grep -q 'control must crackle at least once' || fail "diag control text"
printf '%s\n' "$out" | grep -q 'silence pop judged by Nick' || fail "diag silence text"
printf '%s\n' "$out" | grep -q 'does not decide' || fail "diag does not decide"

: > "$tmp/calls"
PF_FAIL_CMD=tone PF_FAIL_RC=9
export PF_FAIL_CMD PF_FAIL_RC
set +e
run_hw diag 1 >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 9 ] || fail "diag tone failure exit $rc"
printf '%s\n' "speaker" "tone 1000 1000 10 --keep-route" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || {
    echo "diag failure call order:" >&2
    cat "$tmp/calls" >&2
    fail "diag failure order"
}
if grep -q 'does not decide' "$tmp/o.out"; then
    fail "diag failure still prints pass text"
fi
if grep -q 'pass condition:' "$tmp/o.out"; then
    fail "diag failure still prints pass condition"
fi
if ! grep -q 'playback never started' "$tmp/o.err" && \
   ! grep -q 'aborted after' "$tmp/o.err"; then
    fail "diag failure missing abort"
fi

: > "$tmp/calls"
PF_FAIL_CMD=speaker PF_FAIL_RC=3
export PF_FAIL_CMD PF_FAIL_RC
set +e
run_hw diag 1 >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 3 ] || fail "diag speaker failure exit $rc"
printf '%s\n' "speaker" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || {
    echo "diag speaker-failure order:" >&2
    cat "$tmp/calls" >&2
    fail "diag speaker failure order"
}
if grep -q 'PLAY ' "$tmp/o.out"; then
    fail "diag speaker failure printed PLAY"
fi
if grep -q 'does not decide' "$tmp/o.out"; then
    fail "diag speaker failure still prints pass text"
fi
grep -q 'playback never started' "$tmp/o.err" || fail "diag speaker failure missing never-started"

: > "$tmp/calls"
PF_FAIL_CMD=silence PF_FAIL_RC=4
export PF_FAIL_CMD PF_FAIL_RC
set +e
run_hw diag 1 >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 4 ] || fail "diag silence failure exit $rc"
printf '%s\n' "speaker" "tone 1000 1000 10 --keep-route" \
    "tone 1000 1000 10 --hardstop --keep-route" "silence 3000" "mute" > "$tmp/want"
cmp -s "$tmp/want" "$tmp/calls" || {
    echo "diag silence-failure order:" >&2
    cat "$tmp/calls" >&2
    fail "diag silence failure order"
}
if grep -q 'does not decide' "$tmp/o.out"; then
    fail "diag silence failure still prints pass text"
fi
grep -q 'aborted after 1 of 1 tones' "$tmp/o.err" || fail "diag silence failure missing abort"

unset PF_FAIL_CMD PF_FAIL_RC
mkdir -p "$tmp/bin"
cat > "$tmp/bin/sleep" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "${PF_SLEEP_LOG:?}"
exit 0
EOF
chmod 755 "$tmp/bin/sleep"
: > "$tmp/sleeps"
: > "$tmp/calls"
PF_SLEEP_LOG=$tmp/sleeps
export PF_SLEEP_LOG
# busybox ash keeps its own sleep applet, so the PATH stub would never run.
# The host shell honors PATH. The call order above already ran under ash.
PATH="$tmp/bin:$PATH" sh "$SCRIPT" diag >"$tmp/o.out"
clean=$(grep -c '^tone 1000 1000 10 --keep-route$' "$tmp/calls" || true)
[ "$clean" = 10 ] || fail "diag default clean count $clean"
grep -q 'tone 1000 1000 10 --hardstop --keep-route' "$tmp/calls" || fail "diag default missing hardstop"
grep -q '^silence 3000$' "$tmp/calls" || fail "diag default missing silence"
grep -q '^mute$' "$tmp/calls" || fail "diag default missing mute"
[ "$(wc -l < "$tmp/sleeps" | tr -d ' ')" = 9 ] || fail "diag default gap count"
grep -q '^1$' "$tmp/sleeps" || fail "diag gap is not 1 second"
grep -q 'PLAY 10/10' "$tmp/o.out" || fail "diag play 10"
: > "$tmp/calls"
set +e
run_hw diag 0 >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 1 ] || fail "diag 0 exit $rc"
[ ! -s "$tmp/calls" ] || fail "diag 0 called snd"
set +e
run_hw diag 21 >"$tmp/o.out" 2>"$tmp/o.err"
rc=$?
set -e
[ "$rc" -eq 1 ] || fail "diag 21 exit $rc"
[ ! -s "$tmp/calls" ] || fail "diag 21 called snd"

rm -f "$sys/kernel/debug/gpio"
mkdir -p "$sys/kernel/debug"
rmdir "$sys/kernel/debug" 2>/dev/null || rm -rf "$sys/kernel/debug"
out=$(run_hw amp)
[ "$out" = "amp state unknown (debugfs not mounted)" ] || fail "amp missing: $out"

mkdir -p "$sys/kernel/debug"
printf '%s\n' " gpio-1 (PH8 |other ) out lo" \
    " gpio-233 (PH9              |Speaker Amp         ) out lo" \
    > "$sys/kernel/debug/gpio"
out=$(run_hw amp)
printf '%s\n' "$out" | grep -q "Speaker Amp" || fail "amp line: $out"
printf '%s\n' "$out" | grep -q '^amp ' || fail "amp prefix: $out"

printf '%s\n' " gpio-1 (PH8 |other ) out lo" \
    " gpio-233 (                    |audio-amplifier     ) out lo" \
    > "$sys/kernel/debug/gpio"
out=$(run_hw amp)
printf '%s\n' "$out" | grep -q "audio-amplifier" || fail "amp consumer line: $out"
printf '%s\n' "$out" | grep -q "out lo" || fail "amp consumer level: $out"
printf '%s\n' "$out" | grep -q '^amp ' || fail "amp consumer prefix: $out"

echo "test_pf_hw_test ok"
