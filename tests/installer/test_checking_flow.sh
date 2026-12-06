#!/bin/sh
# Background check: ticker rules, tmpfs guard, job stop, and the install gate.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
UI=$ROOT/out/bin/pf1007-installer

fail() {
    printf '%s\n' "test_checking_flow: $*" >&2
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.joblog" ]; then
        printf '%s\n' '--- job log ---' >&2
        cat "$PF_WORK/chk.joblog" >&2 || true
    fi
    exit 1
}

stop_left() {
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.pgid" ]; then
        _pg=$(cat "$PF_WORK/chk.pgid" 2>/dev/null || true)
        if pf_own_group_ok "${_pg:-}"; then
            pf_own_group_signal KILL "$_pg" || true
        fi
        if pf_own_pid_ok "${_pg:-}"; then
            pf_own_pid_signal KILL "$_pg" || true
            wait "$_pg" 2>/dev/null || true
        fi
    fi
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.ticker" ]; then
        _tp=$(cat "$PF_WORK/chk.ticker" 2>/dev/null || true)
        if pf_own_pid_ok "${_tp:-}"; then
            pf_own_pid_signal KILL "$_tp" || true
            wait "$_tp" 2>/dev/null || true
        fi
    fi
}

T=$(mktemp -d)
pf_tmp_register "$T"
W=$(mktemp -d "${TMPDIR:-/tmp}/pf-chk.XXXXXX")
pf_tmp_register "$W"
if [ -n "${PF_CHECK_TIMING:-}" ]; then
    NOTE=$PF_CHECK_TIMING
    mkdir -p "$(dirname "$NOTE")"
else
    NOTE=$T/pf-check-timing.txt
fi
trap 'stop_left; rm -rf "$T" "$W"; pf_tmp_shutdown' EXIT
mkdir -p "$T/p3" "$T/p4" "$T/work" "$T/tgt" "$T/ext"
export PF_INSTALLER_TEST=1
export PF_P3=$T/p3
export PF_P4=$T/p4
export PF_LOG=$T/log
export PF_LIB=$ROOT/image/installer/lib
export PF_TGT=$T/tgt
export PF_UI=/bin/true
export PF_CHECK_INJECT=1
export PF_CHECK_START_DELAY=0
: > "$PF_LOG"

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/verify.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/check.sh"

cat > "$T/tgt/install.sh" << 'EOF'
#!/bin/sh
target_describe() { printf '%s\n' 'question=q' 'risk=r'; }
target_preflight() {
    if [ "${PF_CHECK_JOB_FAIL:-}" = 1 ]; then
        pf_log "job-fail-marker"
        pf_marker_write decision
        pf_report_write E-21 || true
        pf_die E-21 "x" "y"
    fi
    sleep "${PF_CHECK_JOB_SLEEP:-30}"
    return 0
}
target_apply() { pf_log "apply-ran"; return 0; }
EOF

paint_n() {
    if [ -f "$PF_WORK/chk.paints" ]; then
        wc -l < "$PF_WORK/chk.paints" | tr -d ' '
    else
        printf '0\n'
    fi
}

reset_work() {
    stop_left
    PF_WORK=$1
    export PF_WORK
    mkdir -p "$PF_WORK"
    rm -f "$PF_WORK"/chk.* "$PF_WORK"/gz1.p "$PF_WORK"/gz.p "$PF_WORK"/zcat.p
}

# --- estimates match the C helper ---
pair_est() {
    _c=$("$UI" --checking-est "$1" "$2")
    _a=$(pf_check_est_minutes "$1" "$2")
    if [ "$_c" != "$_a" ] || [ "$_c" != "$3" ]; then
        fail "estimate raw=$1 gz=$2 c=$_c awk=$_a want=$3"
    fi
}
pair_est 15600000000 373200000 12
pair_est 32000000000 0 25
pair_est 1000 100 1
pair_est 1000 0 1

# Direct preflight is still the full read. It does not look at a saved result.
if grep -n 'chk.result' "$ROOT/image/installer/targets/install.sh" >/dev/null; then
    fail "target_preflight reads a saved check result"
fi
if ! grep -n 'pf_install_full_verify' "$ROOT/image/installer/targets/install.sh" >/dev/null; then
    fail "target_preflight does not call the full verify"
fi

# Skip branch does not start the job.
awk '
    /PF_TARGET_NAME" = none/ { on = 1 }
    on && /pf_check_start/ { hit = 1 }
    on && /return 0/ { exit }
    END { exit hit ? 1 : 0 }
' "$ROOT/image/installer/pf-firstboot.sh" || fail "skip path starts the check"

# --- ticker rules on injected counters ---
reset_work "$T/work"
export PF_CHECK_RAW_BYTES=170000000
export PF_CHECK_GZ_BYTES=170000000
export PF_CHECK_INJECT=1
pf_checking_init
PF_CHECK_PHASE=1
PF_CHECK_GZ_READ=0
PF_CHECK_RAW_OUT=0
n=0
while [ "$n" -lt 6 ]; do
    n=$((n + 1))
    PF_CHECK_GZ_READ=$((n * 17000000))
    pf_checking_tick_once || fail "pre-join tick"
done
if [ "$(paint_n)" -ne 0 ]; then
    fail "ticker painted before join ($(paint_n))"
fi

rm -f "$PF_WORK/chk.paints" "$PF_WORK/chk.tick" "$PF_WORK/chk.status"
pf_checking_init
: > "$PF_WORK/chk.joined"
n=0
prev=0
while [ "$n" -lt 10 ]; do
    n=$((n + 1))
    PF_CHECK_PHASE=1
    PF_CHECK_GZ_READ=$((n * 17000000))
    pf_checking_tick_once || fail "gap tick"
    pct=$(awk '{ print $2 }' "$PF_WORK/chk.tick")
    if [ "$pct" -lt "$prev" ]; then
        fail "pct decreased $prev -> $pct"
    fi
    if [ "$pct" -gt 99 ]; then
        fail "pct $pct over 99"
    fi
    prev=$pct
done
got=$(paint_n)
if [ "$got" -ne 5 ]; then
    fail "repaint count $got want 5"
fi

# Counters that go backwards must not pull the bar down.
PF_CHECK_GZ_READ=0
pf_checking_tick_once || fail "mono tick"
pct=$(awk '{ print $2 }' "$PF_WORK/chk.tick")
if [ "$pct" -lt "$prev" ]; then
    fail "pct followed a backwards counter"
fi

# Past the end of the work, the bar stays at 99 until the success paint.
export PF_CHECK_RAW_BYTES=22500000
export PF_CHECK_GZ_BYTES=17000000
rm -f "$PF_WORK/chk.tick" "$PF_WORK/chk.status" "$PF_WORK/chk.paints"
pf_checking_init
: > "$PF_WORK/chk.joined"
PF_CHECK_PHASE=2
PF_CHECK_GZ_READ=17000000
PF_CHECK_RAW_OUT=22500000
n=0
while [ "$n" -lt 20 ]; do
    n=$((n + 1))
    pf_checking_tick_once || fail "cap tick"
done
pct=$(awk -F= '$1=="pct"{print $2}' "$PF_WORK/chk.status")
if [ "$pct" -gt 99 ]; then
    fail "running pct $pct"
fi
pf_checking_final pass
pct=$(awk -F= '$1=="pct"{print $2}' "$PF_WORK/chk.status")
st=$(awk -F= '$1=="state"{print $2}' "$PF_WORK/chk.status")
if [ "$pct" != 100 ] || [ "$st" != pass ]; then
    fail "success status $st $pct"
fi

# First 15 seconds stay on the estimate. Almost-done enters and then leaves.
export PF_CHECK_RAW_BYTES=4050000000
export PF_CHECK_GZ_BYTES=340000000
rm -f "$PF_WORK/chk.tick" "$PF_WORK/chk.status" "$PF_WORK/chk.paints"
pf_checking_init
: > "$PF_WORK/chk.joined"
PF_CHECK_PHASE=1
PF_CHECK_GZ_READ=17000000
PF_CHECK_RAW_OUT=0
n=0
while [ "$n" -lt 15 ]; do
    n=$((n + 1))
    PF_CHECK_GZ_READ=$((n * 17000000))
    pf_checking_tick_once || fail "est tick"
    hint=$(awk '{ print $3 }' "$PF_WORK/chk.tick")
    case $hint in
        est:*) ;;
        *) fail "hint $hint during the estimate window" ;;
    esac
done
PF_CHECK_PHASE=2
PF_CHECK_GZ_READ=340000000
PF_CHECK_RAW_OUT=2925000000
pf_checking_tick_once || fail "almost enter"
hint=$(awk '{ print $3 }' "$PF_WORK/chk.tick")
if [ "$hint" != almost ]; then
    fail "did not enter almost (hint $hint)"
fi
n=0
left=0
while [ "$n" -lt 80 ]; do
    n=$((n + 1))
    pf_checking_tick_once || fail "almost leave"
    hint=$(awk '{ print $3 }' "$PF_WORK/chk.tick")
    case $hint in
        left:*) left=1; break ;;
        almost) ;;
        *) fail "hint $hint while leaving almost" ;;
    esac
done
if [ "$left" != 1 ]; then
    fail "almost did not clear"
fi

# Ticker process is gone after stop.
reset_work "$T/work"
export PF_CHECK_RAW_BYTES=15600000000
export PF_CHECK_GZ_BYTES=373200000
pf_checking_init
: > "$PF_WORK/chk.joined"
pf_checking_ticker_start
sleep 1
if [ ! -f "$PF_WORK/chk.ticker" ]; then
    fail "ticker pid file missing"
fi
tp=$(cat "$PF_WORK/chk.ticker")
pf_checking_ticker_stop || fail "ticker stop"
if kill -0 "$tp" 2>/dev/null; then
    fail "ticker still running"
fi

# $W is tmpfs. $T/ext and $T/work are covered only by the ext4 root line.
installer_pin_work_fs tmpfs "$W"

# Non-tmpfs work directory does not start a job.
reset_work "$T/ext"
if pf_work_is_tmpfs; then
    fail "ext4 work looked like tmpfs"
fi
target_preflight() { return 0; }
pf_check_start || fail "guard start"
if [ -f "$PF_WORK/chk.pgid" ]; then
    fail "job started on a non-tmpfs work dir"
fi

# Tmpfs job is niced, and a failure stays off the card.
reset_work "$W"
export PF_CHECK_JOB_SLEEP=30
export PF_CHECK_JOB_FAIL=0
: > "$T/p3/sentinel"
: > "$T/p4/sentinel"
pf_check_start || fail "tmpfs start"
if [ ! -f "$PF_WORK/chk.pgid" ]; then
    fail "tmpfs job did not start"
fi
pg=$(cat "$PF_WORK/chk.pgid")
sleep 0.3
ni=$(ps -o ni= -p "$pg" 2>/dev/null | tr -d ' ')
case ${ni:-} in
    ''|*[!0-9-]*) fail "no niceness for $pg" ;;
esac
parent_ni=$(ps -o ni= -p $$ 2>/dev/null | tr -d ' ')
case ${parent_ni:-} in
    ''|*[!0-9-]*) fail "no parent niceness for $$" ;;
esac
# Product adds at least 10 (nice -n 19 when allowed, else nice -n 10).
# Linux caps niceness at 19, so require job ni >= min(19, parent_ni + 10).
want=$((parent_ni + 10))
if [ "$want" -gt 19 ]; then
    want=19
fi
if [ "$ni" -lt "$want" ]; then
    fail "niceness $ni (parent_ni $parent_ni want $want)"
fi
# At parent ni 19 the cap cannot discriminate check-nice without ionice
# (job and parent both sit at 19). When ionice -c3 works, require idle.
if [ "$parent_ni" -ge 19 ]; then
    if command -v ionice >/dev/null 2>&1 && ionice -c3 true >/dev/null 2>&1; then
        ioc=$(ionice -p "$pg" 2>/dev/null || true)
        case ${ioc:-} in
            idle|idle:*) ;;
            *) fail "ionice ${ioc:-missing} (parent_ni $parent_ni want $want)" ;;
        esac
    fi
fi
pf_check_stop || fail "stop"
if kill -0 "$pg" 2>/dev/null; then
    fail "job still alive after stop"
fi
if [ -f "$PF_WORK/chk.pgid" ] || [ -f "$PF_WORK/chk.status" ]; then
    fail "chk files left after stop"
fi

export PF_CHECK_JOB_FAIL=1
pf_check_start || fail "fail job start"
n=0
while [ "$n" -lt 50 ]; do
    if [ -f "$PF_WORK/chk.result" ]; then
        break
    fi
    n=$((n + 1))
    sleep 0.1
done
if ! grep -qx 'fail E-21' "$PF_WORK/chk.result"; then
    fail "job result $(cat "$PF_WORK/chk.result" 2>/dev/null || echo missing)"
fi
if ! grep -q 'job-fail-marker' "$PF_WORK/chk.reason"; then
    fail "failure reason was not in the tmpfs spool"
fi
if [ -n "$(find "$T/p3" "$T/p4" -name 'chk.*' -print)" ]; then
    fail "job wrote chk files onto the card dirs"
fi
if grep -q 'job-fail-marker' "$T/p3/sentinel" "$T/p4/sentinel" "$PF_LOG"; then
    fail "job log reached the card"
fi
pf_check_stop || true

# Install gate: pass does not paint Checking. Fail does not fall through.
reset_work "$T/work"
export PF_UI=/bin/true
: > "$T/ui.log"
cat > "$T/ui-log" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$PF_UI_LOG"
exit 0
EOF
chmod 755 "$T/ui-log"
export PF_UI=$T/ui-log
export PF_UI_LOG=$T/ui.log
pf_preflight_cheap() { return 0; }
printf 'pass\n' > "$PF_WORK/chk.result"
if ! pf_consent_install_gate; then
    fail "pass gate"
fi
if grep -q -- '--checking' "$T/ui.log"; then
    fail "pass painted Checking"
fi

: > "$T/ui.log"
printf 'fail E-22\n' > "$PF_WORK/chk.result"
set +e
(
    pf_consent_install_gate
) >"$T/gate.out" 2>"$T/gate.err"
grc=$?
set -e
if [ "$grc" -eq 0 ]; then
    fail "fail result returned success"
fi
if ! grep -q 'E-22' "$T/gate.err" "$T/ui.log"; then
    fail "fail result did not surface E-22"
fi

# Cheap checks still run when a pass is already on disk.
: > "$T/cheap.log"
pf_preflight_cheap() {
    printf '%s\n' ran >> "$T/cheap.log"
    PF_VERIFY_CODE=E-22
    export PF_VERIFY_CODE
    return 1
}
printf 'pass\n' > "$PF_WORK/chk.result"
set +e
( pf_consent_install_gate ) >"$T/gate.out" 2>"$T/gate.err"
grc=$?
set -e
if [ "$grc" -eq 0 ]; then
    fail "stale pass skipped the cheap checks"
fi
if ! grep -qx ran "$T/cheap.log"; then
    fail "cheap checks did not run"
fi

# Running: wait, then the success paint. Not-now stops the group.
pf_preflight_cheap() { return 0; }
reset_work "$W"
export PF_CHECK_JOB_FAIL=0
export PF_CHECK_JOB_SLEEP=30
: > "$T/ui.log"
(
    sleep 1
    printf 'pass\n' > "$W/chk.result"
) &
pf_check_start || fail "running start"
if ! pf_consent_install_gate; then
    fail "running gate"
fi
if ! grep -q -- '--checking done 100 done' "$T/ui.log"; then
    fail "running success did not paint done"
fi
pg=$(cat "$W/chk.pgid" 2>/dev/null || true)
if [ -n "${pg:-}" ] && kill -0 "$pg" 2>/dev/null; then
    # The gate returns on pass without stopping a still-live sleeper.
    # The real job exits itself. Stop anything left.
    pf_check_stop || true
fi

# Not now, through the consent function, kills a job started before consent.
reset_work "$W"
export PF_CHECK_JOB_SLEEP=30
export PF_EMMC_TARGET=install
export PF_WORK_DIR=$W
export PF_INSTALLER_ROOT=$ROOT/image/installer
export PF_SCREEN=$T/screen.txt
export PF_TRACE_SPOOL=$T/spool.log
export PF_P1=$T/p1
mkdir -p "$T/p1/firstboot"
cat > "$T/ui-dec" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$PF_UI_LOG"
printf '%s\n' 'DECISION notnow'
exit 0
EOF
chmod 755 "$T/ui-dec"
sed '/^pf_run$/,$d' "$ROOT/image/installer/pf-firstboot.sh" > "$T/fb.sh"
(
    set -eu
    export PF_INSTALLER_TEST=1
    export PF_INSTALLER_ROOT=$ROOT/image/installer
    export PF_WORK_DIR=$W
    export PF_WORK=$W
    export PF_P1=$T/p1
    export PF_P3=$T/p3
    export PF_P4=$T/p4
    export PF_LOG=$T/log
    export PF_SCREEN=$T/screen.txt
    export PF_TRACE_SPOOL=$T/spool.log
    export PF_UI=$T/ui-dec
    export PF_UI_LOG=$T/ui.log
    export PF_EMMC_TARGET=install
    export PF_CHECK_START_DELAY=0
    export PF_CHECK_JOB_SLEEP=30
    export PF_TGT=$T/tgt
    # shellcheck disable=SC1091
    . "$T/fb.sh"
    PF_TGT=$T/tgt
    export PF_TGT
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    : > "$PF_UI_LOG"
    # Consent only reads a job that is already running.
    pf_check_start || {
        printf '%s\n' 'no-start'
        exit 1
    }
    if [ ! -f "$W/chk.pgid" ]; then
        printf '%s\n' 'no-job'
        exit 1
    fi
    # Match this job, not every command line on the machine that mentions the script.
    pg=$(cat "$W/chk.pgid")
    pf_consent
    if pf_own_group_alive "$pg"; then
        printf '%s\n' still-running
        exit 1
    fi
    if [ -f "$W/chk.pgid" ]; then
        printf '%s\n' pgid-left
        exit 1
    fi
) >"$T/notnow.out" 2>"$T/notnow.err" || fail "not now left the job running"
if ! grep -q -- '--check-status' "$T/ui.log"; then
    fail "consent did not pass --check-status"
fi

# pf_on_exit stops the job. The shell has not exited yet, so the EXIT trap
# is not what killed it.
reset_work "$W"
export PF_CHECK_JOB_FAIL=0
export PF_CHECK_JOB_SLEEP=30
export PF_UI=/bin/true
pf_check_start || fail "exit-stop start"
pg=$(cat "$PF_WORK/chk.pgid")
sleep 0.2
if ! kill -0 "$pg" 2>/dev/null; then
    fail "exit-stop job was not alive"
fi
pf_on_exit || fail "on_exit"
if kill -0 "$pg" 2>/dev/null; then
    fail "exit path left the job"
fi

# pf_die stops the job with the exit trap cleared, so only that path can.
reset_work "$W"
pf_check_start || fail "die-stop start"
pg=$(cat "$PF_WORK/chk.pgid")
sleep 0.2
if ! kill -0 "$pg" 2>/dev/null; then
    fail "die-stop job was not alive"
fi
set +e
(
    trap - EXIT
    trap - ERR
    pf_die E-21 "backup failed its check" "write the card again"
) >"$T/die.out" 2>"$T/die.err"
set -e
# The job is the parent's child. wait inside pf_die's subshell cannot reap
# it, so a stopped leader stays a zombie and kill -0 still succeeds.
_dst=$(ps -o stat= -p "$pg" 2>/dev/null | tr -d ' ')
case ${_dst:-gone} in
    gone|Z|Z*) ;;
    *) fail "pf_die left the job ($_dst)" ;;
esac
wait "$pg" 2>/dev/null || true

# Baseline: one second per tick at the spec speeds. Record the repaint count.
export PF_CHECK_INJECT=1
export PF_CHECK_RAW_BYTES=15600000000
export PF_CHECK_GZ_BYTES=373200000
reset_work "$T/work"
pf_checking_init
: > "$PF_WORK/chk.joined"
gread=0
rout=0
phase=1
n=0
prev=0
while [ "$n" -lt 730 ]; do
    n=$((n + 1))
    if [ "$phase" -eq 1 ]; then
        gread=$((gread + 17000000))
        if [ "$gread" -ge 373200000 ]; then
            gread=373200000
            phase=2
        fi
        PF_CHECK_PHASE=1
        PF_CHECK_GZ_READ=$gread
        PF_CHECK_RAW_OUT=0
    else
        rout=$((rout + 22500000))
        if [ "$rout" -gt 15600000000 ]; then
            rout=15600000000
        fi
        PF_CHECK_PHASE=2
        PF_CHECK_GZ_READ=373200000
        PF_CHECK_RAW_OUT=$rout
    fi
    pf_checking_tick_once || fail "baseline tick $n"
    pct=$(awk '{ print $2 }' "$PF_WORK/chk.tick")
    hint=$(awk '{ print $3 }' "$PF_WORK/chk.tick")
    if [ "$pct" -gt 99 ] || [ "$pct" -lt "$prev" ]; then
        fail "baseline pct $pct prev $prev"
    fi
    case $hint in
        *":0"|almost|est:*|left:*) ;;
        *) fail "baseline hint $hint" ;;
    esac
    case $hint in
        *:0*) fail "zero minute hint" ;;
    esac
    prev=$pct
done
base=$(paint_n)
printf 'baseline repaints %s\n' "$base" >> "$NOTE"
if [ "$base" -lt 40 ] || [ "$base" -gt 180 ]; then
    fail "baseline repaints $base"
fi
pct=$(awk -F= '$1=="pct"{print $2}' "$PF_WORK/chk.status")
if [ "$pct" -gt 99 ]; then
    fail "baseline ended at $pct"
fi

printf 'flow ok baseline %s\n' "$base" >> "$NOTE"
echo "test_checking_flow ok"
