#!/bin/sh
# Hermetic wpa_cli action-script tests. No network, no root, no real udhcpc.
# Placeholder names only. Nothing here is a real network.
set -u
H=$(cd "$(dirname "$0")" && pwd)
PROP=$H/../../wpa-action.proposed.sh
CUR=$H/frame-current.sh
fail=0
pass=0
REAL_PID=
PF_PROC_OVERRIDE=
host_pf_sum=
host_log_sum=
if [ -f /run/pf1007-udhcpc.wlan0.pid ]; then
    host_pf_sum=$(sha256sum /run/pf1007-udhcpc.wlan0.pid | awk 'NR==1 { print $1 }')
fi
if [ -f /tmp/wpa-action.log ]; then
    host_log_sum=$(sha256sum /tmp/wpa-action.log | awk 'NR==1 { print $1 }')
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/wpa-action.XXXXXX") || exit 1

cleanup() {
    if [ -n "$REAL_PID" ]; then
        /bin/kill -s TERM "$REAL_PID" 2>/dev/null || true
        /bin/kill -s KILL "$REAL_PID" 2>/dev/null || true
        wait "$REAL_PID" 2>/dev/null || true
    fi
    rm -rf "$T"
}
trap cleanup EXIT INT TERM

report() {
    if [ "$1" -eq 0 ]; then
        pass=$((pass + 1))
        echo "ok   $2"
    else
        fail=$((fail + 1))
        echo "FAIL $2"
        if [ -n "${3:-}" ]; then
            printf '%s\n' "$3"
        fi
    fi
}

detail() {
    printf '%s\n' "--- log ---"
    cat "$LOG" 2>/dev/null || true
    printf '%s\n' "--- udhcpc ---"
    cat "$UDHCPC_ARGV" 2>/dev/null || true
    printf '%s\n' "--- kill ---"
    cat "$KILL_LOG" 2>/dev/null || true
    printf '%s\n' "--- deconfig ---"
    cat "$DECONFIG_LOG" 2>/dev/null || true
    printf '%s\n' "--- stderr ---"
    cat "$T/err" 2>/dev/null || true
}

BIN=$T/bin
RUN=$T/run
FAKE_PROC=$T/proc
LOG=$T/wpa-action.log
UDHCPC_ARGV=$T/udhcpc.argv
KILL_LOG=$T/kill.log
DECONFIG_LOG=$T/deconfig.log
SCRIPT=$T/udhcpc.script
mkdir -p "$BIN" "$RUN" "$FAKE_PROC"
: > "$LOG"
: > "$UDHCPC_ARGV"
: > "$KILL_LOG"
: > "$DECONFIG_LOG"
printf '100\n' > "$FAKE_PROC/nextid"

export FAKE_PROC UDHCPC_ARGV KILL_LOG DECONFIG_LOG RUN

cat > "$BIN/udhcpc" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$UDHCPC_ARGV"
pidfile=
prev=
for a in "$@"; do
    if [ "$prev" = "-p" ]; then
        pidfile=$a
    fi
    prev=$a
done
case $pidfile in
    "$RUN"/*) ;;
    *) exit 0 ;;
esac
n=$(cat "$FAKE_PROC/nextid")
printf '%s\n' "$((n + 1))" > "$FAKE_PROC/nextid"
printf '%s\n' "$n" > "$pidfile"
mkdir -p "$FAKE_PROC/$n"
printf '%s\n' udhcpc > "$FAKE_PROC/$n/comm"
: > "$FAKE_PROC/$n/cmdline"
printf '%s\000' udhcpc >> "$FAKE_PROC/$n/cmdline"
for a in "$@"; do
    printf '%s\000' "$a" >> "$FAKE_PROC/$n/cmdline"
done
exit 0
EOF

cat > "$BIN/kill" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$KILL_LOG"
sig=
pid=
expect=0
for a in "$@"; do
    if [ "$expect" -eq 1 ]; then
        sig=$a
        expect=0
        continue
    fi
    case $a in
        -s) expect=1 ;;
        -TERM|-SIGTERM) sig=TERM ;;
        -KILL|-SIGKILL) sig=KILL ;;
        *) ;;
    esac
    case $a in
        *[!0-9]*) ;;
        [0-9]*) pid=$a ;;
    esac
done
case $pid in
    ''|*[!0-9]*) pid= ;;
esac
if [ -n "${ALLOW_PID:-}" ] && [ "$pid" = "$ALLOW_PID" ]; then
    /bin/kill -s "$sig" "$pid" 2>/dev/null || true
    i=0
    while [ "$i" -lt 40 ]; do
        if [ ! -d "/proc/$pid" ]; then
            break
        fi
        if [ ! -s "/proc/$pid/cmdline" ]; then
            break
        fi
        sleep 0.05
        i=$((i + 1))
    done
    exit 0
fi
if [ "$sig" = "TERM" ] && [ -f "$FAKE_PROC/ignore-term" ]; then
    exit 0
fi
# Only a pid directory we created. Never a short path, never the host /proc.
case ${FAKE_PROC:-} in
    /*/*) ;;
    *) exit 0 ;;
esac
case $FAKE_PROC in
    /|/proc|/proc/*|/run|/run/*) exit 0 ;;
esac
if [ -n "$pid" ] && [ -d "$FAKE_PROC/$pid" ]; then
    rm -rf "$FAKE_PROC/$pid"
fi
exit 0
EOF

cat > "$SCRIPT" << 'EOF'
#!/bin/sh
printf 'args=%s\n' "$*" >> "$DECONFIG_LOG"
if [ -n "${interface+x}" ]; then
    printf 'interface=%s\n' "$interface" >> "$DECONFIG_LOG"
else
    printf 'interface-unset\n' >> "$DECONFIG_LOG"
fi
exit 0
EOF
chmod 755 "$BIN/udhcpc" "$BIN/kill" "$SCRIPT"

reset_case() {
    : > "$UDHCPC_ARGV"
    : > "$KILL_LOG"
    : > "$DECONFIG_LOG"
    : > "$LOG"
    : > "$T/out"
    : > "$T/err"
    rm -rf "$FAKE_PROC"
    mkdir -p "$FAKE_PROC" "$RUN"
    printf '100\n' > "$FAKE_PROC/nextid"
    rm -f "$RUN"/pf1007-udhcpc.*.pid
}

invoke() {
    ifn=$1
    ev=$2
    polls=${3-}
    proc_root=$FAKE_PROC
    if [ -n "$PF_PROC_OVERRIDE" ]; then
        proc_root=$PF_PROC_OVERRIDE
    fi
    if [ -n "$polls" ]; then
        PF_UDHCPC_STOP_POLLS=$polls \
            PF_WPA_ACTION_TEST=1 \
            PF_RUN_DIR="$RUN" \
            PF_PROC="$proc_root" \
            PF_UDHCPC_SCRIPT="$SCRIPT" \
            PF_WPA_ACTION_LOG="$LOG" \
            PATH="$BIN:$PATH" \
            sh "$PROP" "$ifn" "$ev" >"$T/out" 2>"$T/err"
    else
        PF_WPA_ACTION_TEST=1 \
            PF_RUN_DIR="$RUN" \
            PF_PROC="$proc_root" \
            PF_UDHCPC_SCRIPT="$SCRIPT" \
            PF_WPA_ACTION_LOG="$LOG" \
            PATH="$BIN:$PATH" \
            sh "$PROP" "$ifn" "$ev" >"$T/out" 2>"$T/err"
    fi
}

pidf_for() {
    printf '%s\n' "$RUN/pf1007-udhcpc.$1.pid"
}

live_count() {
    n=0
    for d in "$FAKE_PROC"/*; do
        [ -d "$d" ] || continue
        base=$(basename "$d")
        case $base in
            *[!0-9]*) continue ;;
        esac
        if [ -f "$d/comm" ]; then
            n=$((n + 1))
        fi
    done
    printf '%s\n' "$n"
}

plant_proc() {
    ppid=$1
    pcomm=$2
    shift 2
    mkdir -p "$FAKE_PROC/$ppid"
    printf '%s\n' "$pcomm" > "$FAKE_PROC/$ppid/comm"
    : > "$FAKE_PROC/$ppid/cmdline"
    for a in "$@"; do
        printf '%s\000' "$a" >> "$FAKE_PROC/$ppid/cmdline"
    done
}

# $1 name, $2 proc dir that must still exist (or "-")
expect_stale() {
    name=$1
    keep=$2
    : > "$KILL_LOG"
    : > "$UDHCPC_ARGV"
    : > "$DECONFIG_LOG"
    invoke wlan0 DISCONNECTED
    rc=$?
    why=
    [ "$rc" -eq 0 ] || why="$why rc=$rc"
    if [ -s "$KILL_LOG" ]; then
        why="$why killed"
    fi
    [ ! -e "$RUN/pf1007-udhcpc.wlan0.pid" ] || why="$why pidfile"
    [ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
    grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why deconfig"
    grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
    if [ "$keep" != "-" ] && [ ! -d "$keep" ]; then
        why="$why proc-removed"
    fi
    if [ -n "$why" ]; then
        report 1 "$name" "$why
$(detail)"
    else
        report 0 "$name"
    fi
}

# Fixed text from the device script. The dollars are not this shell's variables.
# shellcheck disable=SC2016
if grep -F -q 'udhcpc -i "$1" -s $S -q -n -t 5' "$CUR" \
    && grep -F -q 'killall -q udhcpc' "$CUR"; then
    report 0 frame-current-oneshot-q-n
else
    report 1 frame-current-oneshot-q-n "fixture lost the one-shot command"
fi

sum=$(sha256sum "$CUR" | awk 'NR==1 { print $1 }')
if grep -F -q "$sum" "$PROP" && grep -F -q 'sdboot/stage2/wpa-action.sh' "$PROP"; then
    report 0 proposed-header-pin
else
    report 1 proposed-header-pin "header does not name the source file and sha256"
fi

if grep -q 'killall' "$PROP"; then
    report 1 proposed-no-killall
else
    report 0 proposed-no-killall
fi

# shellcheck disable=SC2016
if grep -F -q 'udhcpc -i "$1" -s "$S" -p "$PIDF" -t 5 -b' "$PROP"; then
    report 0 proposed-command-line
else
    report 1 proposed-command-line
fi

if grep -F -q 'RUN_DIR=/run' "$PROP" \
    && grep -F -q 'PROC=/proc' "$PROP" \
    && grep -F -q 'S=/usr/share/pf1007/udhcpc.script' "$PROP" \
    && grep -F -q 'L=/tmp/wpa-action.log' "$PROP" \
    && grep -F -q 'PF_WPA_ACTION_TEST' "$PROP"; then
    report 0 fixed-paths
else
    report 1 fixed-paths
fi

reset_case
invoke wlan0 CONNECTED
rc=$?
pidf=$(pidf_for wlan0)
want="-i wlan0 -s $SCRIPT -p $pidf -t 5 -b"
got=$(tail -n 1 "$UDHCPC_ARGV" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ "$got" = "$want" ] || why="$why argv"
case $got in
    *" -q "*|*" -n "*|*" -q"|"-q "*|*"-n "|*"-n") why="$why flag" ;;
esac
[ -f "$pidf" ] || why="$why no-pidfile"
pid=$(cat "$pidf" 2>/dev/null || true)
[ -n "$pid" ] || why="$why empty-pid"
[ -f "$FAKE_PROC/$pid/comm" ] || why="$why no-proc"
[ "$(live_count)" -eq 1 ] || why="$why live"
grep -E -q '^[0-9]+([.][0-9]+)? CONNECTED wlan0$' "$LOG" || why="$why stamp"
grep -F -x -q 'udhcpc rc=0' "$LOG" || why="$why udhcpc-rc"
[ ! -s "$DECONFIG_LOG" ] || why="$why deconfig"
[ ! -s "$KILL_LOG" ] || why="$why kill"
if tr '\000' '\n' < "$FAKE_PROC/$pid/cmdline" | grep -F -x -q -e "$pidf"; then
    :
else
    why="$why cmdline"
fi
if [ -n "$why" ]; then
    report 1 connected-renewing "$why
$(detail)"
else
    report 0 connected-renewing
fi

pid1=$pid
: > "$KILL_LOG"
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED
rc=$?
pid2=$(cat "$pidf" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
[ -n "$pid1" ] && [ -n "$pid2" ] && [ "$pid1" != "$pid2" ] || why="$why pids"
grep -F -x -q -e "-s TERM $pid1" "$KILL_LOG" || why="$why no-term"
if grep -F -q -e "-s KILL" "$KILL_LOG"; then
    why="$why kill"
fi
if grep -F -q -e "-s TERM $pid2" "$KILL_LOG"; then
    why="$why term-new"
fi
[ ! -d "$FAKE_PROC/$pid1" ] || why="$why old-proc"
[ -d "$FAKE_PROC/$pid2" ] || why="$why new-proc"
[ "$(live_count)" -eq 1 ] || why="$why live=$(live_count)"
lines=$(wc -l < "$UDHCPC_ARGV" | tr -d ' ')
[ "$lines" -eq 1 ] || why="$why argv-lines"
got=$(tail -n 1 "$UDHCPC_ARGV")
[ "$got" = "$want" ] || why="$why argv"
if [ -n "$why" ]; then
    report 1 connected-again-one-instance "$why
$(detail)"
else
    report 0 connected-again-one-instance
fi

: > "$KILL_LOG"
: > "$UDHCPC_ARGV"
: > "$DECONFIG_LOG"
invoke wlan0 DISCONNECTED
rc=$?
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q -e "-s TERM $pid2" "$KILL_LOG" || why="$why no-term"
[ ! -e "$pidf" ] || why="$why pidfile"
[ ! -d "$FAKE_PROC/$pid2" ] || why="$why proc"
[ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why args"
grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
grep -E -q '^[0-9]+([.][0-9]+)? DISCONNECTED wlan0$' "$LOG" || why="$why stamp"
[ "$(live_count)" -eq 0 ] || why="$why live"
if [ -n "$why" ]; then
    report 1 disconnected-deconfig "$why
$(detail)"
else
    report 0 disconnected-deconfig
fi

reset_case
invoke wlan0 CONNECTED
pid_w0=$(cat "$(pidf_for wlan0)")
: > "$KILL_LOG"
invoke wlan1 CONNECTED
pid_w1=$(cat "$(pidf_for wlan1)")
why=
[ -d "$FAKE_PROC/$pid_w0" ] || why="$why wlan0-died"
[ -d "$FAKE_PROC/$pid_w1" ] || why="$why wlan1-missing"
[ "$pid_w0" != "$pid_w1" ] || why="$why same-pid"
[ ! -s "$KILL_LOG" ] || why="$why kill"
[ "$(live_count)" -eq 2 ] || why="$why live"
got=$(tail -n 1 "$UDHCPC_ARGV")
want1="-i wlan1 -s $SCRIPT -p $(pidf_for wlan1) -t 5 -b"
[ "$got" = "$want1" ] || why="$why argv"
: > "$KILL_LOG"
invoke wlan0 DISCONNECTED
[ ! -d "$FAKE_PROC/$pid_w0" ] || why="$why wlan0-survived"
[ -d "$FAKE_PROC/$pid_w1" ] || why="$why wlan1-died"
grep -F -x -q -e "-s TERM $pid_w0" "$KILL_LOG" || why="$why no-term-w0"
if grep -F -q -e "$pid_w1" "$KILL_LOG"; then
    why="$why killed-w1"
fi
if [ -n "$why" ]; then
    report 1 separate-ifname "$why
$(detail)"
else
    report 0 separate-ifname
fi

reset_case
pidf=$(pidf_for wlan0)
plant_proc 200 sleep udhcpc -p "$pidf"
printf '%s\n' 200 > "$pidf"
expect_stale stale-comm-not-udhcpc "$FAKE_PROC/200"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 201 udhcpc udhcpc -i wlan0 -p "$RUN/other.pid"
printf '%s\n' 201 > "$pidf"
expect_stale stale-cmdline-without-pidfile "$FAKE_PROC/201"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 202 udhcpc udhcpc -p "${pidf}.extra"
printf '%s\n' 202 > "$pidf"
expect_stale stale-cmdline-substring "$FAKE_PROC/202"

reset_case
pidf=$(pidf_for wlan0)
printf '%s\n' 'abc' > "$pidf"
expect_stale stale-pid-nonnumeric -
reset_case
printf '12x4\n' > "$pidf"
expect_stale stale-pid-nonnumeric-mixed -
reset_case
printf '12\n34\n' > "$pidf"
expect_stale stale-pid-newline -

reset_case
pidf=$(pidf_for wlan0)
printf '12345678\n' > "$pidf"
expect_stale stale-pid-huge-8digits -
reset_case
i=0
long=
while [ "$i" -lt 64 ]; do
    long=${long}9
    i=$((i + 1))
done
printf '%s\n' "$long" > "$pidf"
expect_stale stale-pid-huge-64digits -

reset_case
pidf=$(pidf_for wlan0)
: > "$pidf"
expect_stale stale-pid-empty -
reset_case
printf '\n' > "$pidf"
expect_stale stale-pid-newline-only -

reset_case
pidf=$(pidf_for wlan0)
plant_proc 1 udhcpc udhcpc -p "$pidf"
printf '%s\n' 1 > "$pidf"
expect_stale stale-pid-one "$FAKE_PROC/1"

reset_case
plant_proc 1 udhcpc udhcpc -p "$pidf"
printf '%s\n' 0 > "$pidf"
expect_stale stale-pid-zero "$FAKE_PROC/1"

reset_case
plant_proc 1 udhcpc udhcpc -p "$pidf"
printf '%s\n' 01 > "$pidf"
expect_stale stale-pid-leading-zero "$FAKE_PROC/1"

reset_case
pidf=$(pidf_for wlan0)
plant_proc 203 udhcpc udhcpc -p "$pidf"
printf '%s\n' 203 > "$RUN/pid-target"
ln -s "$RUN/pid-target" "$pidf"
expect_stale stale-pidfile-symlink "$FAKE_PROC/203"
if [ -f "$RUN/pid-target" ]; then
    report 0 stale-pidfile-symlink-target-kept
else
    report 1 stale-pidfile-symlink-target-kept
fi

reset_case
invoke wlan0 CONNECTED
pidf=$(pidf_for wlan0)
pid1=$(cat "$pidf")
printf 'x\n' > "$FAKE_PROC/ignore-term"
: > "$KILL_LOG"
: > "$UDHCPC_ARGV"
invoke wlan0 CONNECTED 1
rc=$?
pid2=$(cat "$pidf" 2>/dev/null || true)
why=
[ "$rc" -eq 0 ] || why="$why rc=$rc"
grep -F -x -q -e "-s TERM $pid1" "$KILL_LOG" || why="$why no-term"
grep -F -x -q -e "-s KILL $pid1" "$KILL_LOG" || why="$why no-kill"
[ ! -d "$FAKE_PROC/$pid1" ] || why="$why old-proc"
[ -d "$FAKE_PROC/$pid2" ] || why="$why new-proc"
[ "$(live_count)" -eq 1 ] || why="$why live=$(live_count)"
[ "$pid1" != "$pid2" ] || why="$why same-pid"
if [ -n "$why" ]; then
    report 1 ignores-term-then-kill "$why
$(detail)"
else
    report 0 ignores-term-then-kill
fi

reset_case
why=
for name in WLAN0 'wlan0;x' wlan012345678901 1wlan 'wlan0.1' '..'; do
    : > "$LOG"
    : > "$UDHCPC_ARGV"
    : > "$KILL_LOG"
    invoke "$name" CONNECTED
    rc=$?
    [ "$rc" -eq 0 ] || why="$why rc:$name"
    [ ! -s "$UDHCPC_ARGV" ] || why="$why started:$name"
    [ ! -s "$KILL_LOG" ] || why="$why kill:$name"
    # shellcheck disable=SC2086
    found=0
    for f in "$RUN"/pf1007-udhcpc.*.pid; do
        if [ -e "$f" ]; then
            found=1
        fi
    done
    [ "$found" -eq 0 ] || why="$why pidfile:$name"
    grep -E -q '^[0-9]+([.][0-9]+)? bad ifname$' "$LOG" || why="$why log:$name"
done
: > "$LOG"
: > "$UDHCPC_ARGV"
invoke "" CONNECTED
rc=$?
[ "$rc" -eq 0 ] || why="$why rc-empty"
[ ! -s "$UDHCPC_ARGV" ] || why="$why started-empty"
grep -E -q '^[0-9]+([.][0-9]+)? bad ifname$' "$LOG" || why="$why log-empty"
if [ -n "$why" ]; then
    report 1 bad-ifname "$why
$(detail)"
else
    report 0 bad-ifname
fi

reset_case
why=
invoke wlan0 SCAN-RESULTS
rc=$?
[ "$rc" -eq 0 ] || why="$why rc"
[ ! -s "$LOG" ] || why="$why log"
[ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
[ ! -s "$KILL_LOG" ] || why="$why kill"
[ ! -s "$DECONFIG_LOG" ] || why="$why deconfig"
invoke wlan0 connected
rc=$?
[ "$rc" -eq 0 ] || why="$why rc-lower"
[ ! -s "$LOG" ] || why="$why log-lower"
PF_WPA_ACTION_TEST=1 \
    PF_RUN_DIR="$RUN" \
    PF_PROC="$FAKE_PROC" \
    PF_UDHCPC_SCRIPT="$SCRIPT" \
    PF_WPA_ACTION_LOG="$LOG" \
    PATH="$BIN:$PATH" \
    sh "$PROP" wlan0 >"$T/out" 2>"$T/err"
rc=$?
[ "$rc" -eq 0 ] || why="$why rc-missing-event"
[ ! -s "$LOG" ] || why="$why log-missing-event"
if [ -n "$why" ]; then
    report 1 unknown-event "$why
$(detail)"
else
    report 0 unknown-event
fi

refuse_one() {
    rname=$1
    shift
    : > "$UDHCPC_ARGV"
    : > "$T/err"
    # shellcheck disable=SC2086
    env "$@" sh "$PROP" wlan0 CONNECTED >"$T/out" 2>"$T/err"
    rc=$?
    why=
    [ "$rc" -eq 1 ] || why="$why rc=$rc"
    grep -F -q 'wpa-action: test mode requires PF_RUN_DIR and PF_PROC' "$T/err" || why="$why stderr"
    [ ! -s "$UDHCPC_ARGV" ] || why="$why udhcpc"
    if [ -n "$why" ]; then
        report 1 "$rname" "$why
$(detail)"
    else
        report 0 "$rname"
    fi
}

refuse_one test-mode-refuses-unset \
    -u PF_RUN_DIR -u PF_PROC -u PF_UDHCPC_SCRIPT -u PF_WPA_ACTION_LOG \
    PF_WPA_ACTION_TEST=1 PATH="$BIN:$PATH"
refuse_one test-mode-refuses-no-run-dir \
    -u PF_RUN_DIR \
    PF_WPA_ACTION_TEST=1 PF_PROC="$FAKE_PROC" PATH="$BIN:$PATH"
refuse_one test-mode-refuses-no-proc \
    -u PF_PROC \
    PF_WPA_ACTION_TEST=1 PF_RUN_DIR="$RUN" PATH="$BIN:$PATH"
refuse_one test-mode-refuses-empty \
    PF_WPA_ACTION_TEST=1 PF_RUN_DIR= PF_PROC= PATH="$BIN:$PATH"
host_why=
if [ -z "$host_pf_sum" ]; then
    if [ -e /run/pf1007-udhcpc.wlan0.pid ]; then
        host_why="$host_why created-pidfile"
    fi
else
    now=$(sha256sum /run/pf1007-udhcpc.wlan0.pid | awk 'NR==1 { print $1 }')
    [ "$now" = "$host_pf_sum" ] || host_why="$host_why pidfile-changed"
fi
if [ -z "$host_log_sum" ]; then
    if [ -e /tmp/wpa-action.log ]; then
        host_why="$host_why created-log"
    fi
else
    now=$(sha256sum /tmp/wpa-action.log | awk 'NR==1 { print $1 }')
    [ "$now" = "$host_log_sum" ] || host_why="$host_why log-changed"
fi
if [ -n "$host_why" ]; then
    report 1 host-paths-untouched "$host_why"
else
    report 0 host-paths-untouched
fi

if sh -n "$PROP"; then
    report 0 proposed-sh-n
else
    report 1 proposed-sh-n
fi
if sh -n "$H/run.sh"; then
    report 0 run-sh-n
else
    report 1 run-sh-n
fi

sc=
if [ -x "${HOME:-/nonexistent}/.local/bin/shellcheck" ]; then
    sc="${HOME:-/nonexistent}/.local/bin/shellcheck"
else
    sc=$(command -v shellcheck 2>/dev/null || true)
fi
if [ -z "$sc" ]; then
    echo "note shellcheck skipped: not installed"
else
    sc_out=$("$sc" -s sh "$PROP" 2>&1) && sc_rc=0 || sc_rc=$?
    if [ "$sc_rc" -eq 0 ]; then
        report 0 proposed-shellcheck
    else
        report 1 proposed-shellcheck "$sc_out"
    fi
    sc_out=$("$sc" -s sh "$H/run.sh" 2>&1) && sc_rc=0 || sc_rc=$?
    if [ "$sc_rc" -eq 0 ]; then
        report 0 run-shellcheck
    else
        report 1 run-shellcheck "$sc_out"
    fi
fi

real_udhcpc() {
    py=$(command -v python3 2>/dev/null || true)
    if [ -z "$py" ]; then
        echo "note real-udhcpc skipped: python3 missing"
        return
    fi
    reset_case
    pidf=$(pidf_for wlan0)
    "$py" -c 'import time
open("/proc/self/comm", "w").write("udhcpc")
time.sleep(30)
' "$pidf" &
    rpid=$!
    REAL_PID=$rpid
    i=0
    ok=0
    while [ "$i" -lt 40 ]; do
        c=
        IFS= read -r c < "/proc/$rpid/comm" 2>/dev/null || c=
        if [ "$c" = "udhcpc" ]; then
            ok=1
            break
        fi
        sleep 0.05
        i=$((i + 1))
    done
    if [ "$ok" -ne 1 ]; then
        /bin/kill -s TERM "$rpid" 2>/dev/null || true
        wait "$rpid" 2>/dev/null || true
        REAL_PID=
        echo "note real-udhcpc skipped: comm did not become udhcpc"
        return
    fi
    if ! tr '\000' '\n' < "/proc/$rpid/cmdline" | grep -F -x -q -e "$pidf"; then
        /bin/kill -s TERM "$rpid" 2>/dev/null || true
        wait "$rpid" 2>/dev/null || true
        REAL_PID=
        echo "note real-udhcpc skipped: cmdline has no pidfile"
        return
    fi
    printf '%s\n' "$rpid" > "$pidf"
    ALLOW_PID=$rpid
    export ALLOW_PID
    PF_PROC_OVERRIDE=/proc
    : > "$KILL_LOG"
    : > "$DECONFIG_LOG"
    invoke wlan0 DISCONNECTED 1
    rc=$?
    unset ALLOW_PID
    PF_PROC_OVERRIDE=
    wait "$rpid" 2>/dev/null || true
    REAL_PID=
    why=
    [ "$rc" -eq 0 ] || why="$why rc=$rc"
    grep -F -x -q -e "-s TERM $rpid" "$KILL_LOG" || why="$why no-term"
    if grep -F -q -e "-s KILL" "$KILL_LOG"; then
        why="$why unexpected-kill"
    fi
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        case $line in
            "-s TERM $rpid"|"-s KILL $rpid") ;;
            *) why="$why stray:$line" ;;
        esac
    done < "$KILL_LOG"
    [ ! -e "$pidf" ] || why="$why pidfile"
    grep -F -x -q 'interface=wlan0' "$DECONFIG_LOG" || why="$why iface"
    grep -F -x -q 'args=deconfig' "$DECONFIG_LOG" || why="$why args"
    if [ -n "$why" ]; then
        report 1 real-udhcpc "$why
$(detail)"
    else
        report 0 real-udhcpc
    fi
}
real_udhcpc

echo "wpa-action tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
