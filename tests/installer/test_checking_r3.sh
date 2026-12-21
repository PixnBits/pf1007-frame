#!/bin/sh
# r3: the backup check starts once the backup is verified, before extract
# and touch. Consent only reads the result. Host-only and deterministic.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
INST=${PF_INSTALLER_ROOT:-$ROOT/image/installer}

fail() {
    printf '%s\n' "test_checking_r3: $*" >&2
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.joblog" ]; then
        printf '%s\n' '--- job log ---' >&2
        cat "$PF_WORK/chk.joblog" >&2 || true
    fi
    exit 1
}

stop_pg() {
    _sp=${1:-}
    pf_own_group_signal CONT "$_sp" || true
    if pf_own_group_ok "$_sp"; then
        pf_own_group_signal KILL "$_sp" || true
    fi
    if pf_own_pid_ok "$_sp"; then
        pf_own_pid_signal KILL "$_sp" || true
        wait "$_sp" 2>/dev/null || true
    fi
}

# check-job.sh is started with setsid from a subshell. After that subshell
# exits, pf_own_group_ok will not signal it, and pf_check_stop deletes
# chk.pgid even when the signal was refused. A forked ticker keeps the
# same argv, so both show up as this script. Kill any of them whose path
# is under this test's temp dir.
cinst_job_pids() {
    [ -n "${T:-}" ] || return 0
    for _pd in /proc/[0-9]*; do
        _pid=${_pd#/proc/}
        [ "$_pid" = "$$" ] && continue
        [ -r "$_pd/cmdline" ] || continue
        _cmd=$(tr '\0' ' ' < "$_pd/cmdline" 2>/dev/null || true)
        case $_cmd in
            *"$T"/*check-job.sh*) printf '%s\n' "$_pid" ;;
        esac
    done
}

stop_cinst_jobs() {
    _self_pg=$(ps -o pgid= -p $$ 2>/dev/null | tr -d ' ' || true)
    for _pid in $(cinst_job_pids); do
        _pg=$(ps -o pgid= -p "$_pid" 2>/dev/null | tr -d ' ' || true)
        if [ -n "$_pg" ] && [ "$_pg" != "$$" ] && [ "$_pg" != "${_self_pg:-}" ]; then
            kill -KILL -"$_pg" 2>/dev/null || true
        fi
        kill -KILL "$_pid" 2>/dev/null || true
        wait "$_pid" 2>/dev/null || true
    done
}

stop_left() {
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.contpid" ]; then
        _cp=$(cat "$PF_WORK/chk.contpid" 2>/dev/null || true)
        if pf_own_pid_ok "${_cp:-}"; then
            pf_own_pid_signal TERM "$_cp" || true
            wait "$_cp" 2>/dev/null || true
        fi
    fi
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.pgid" ]; then
        stop_pg "$(cat "$PF_WORK/chk.pgid" 2>/dev/null || true)"
    fi
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.ticker" ]; then
        _tp=$(cat "$PF_WORK/chk.ticker" 2>/dev/null || true)
        if pf_own_pid_ok "${_tp:-}"; then
            pf_own_pid_signal KILL "$_tp" || true
            wait "$_tp" 2>/dev/null || true
        fi
    fi
    stop_cinst_jobs
}

T=$(mktemp -d)
pf_tmp_register "$T"
W=$(mktemp -d "${TMPDIR:-/tmp}/pf-r3.XXXXXX")
pf_tmp_register "$W"
if [ -n "${PF_CHECK_TIMING:-}" ]; then
    NOTE=$PF_CHECK_TIMING
    mkdir -p "$(dirname "$NOTE")"
else
    NOTE=$T/pf-check-timing.txt
fi
trap 'stop_left; rm -rf "$T" "$W"; pf_tmp_shutdown' EXIT
mkdir -p "$T/p1/firstboot" "$T/p3" "$T/p4" "$T/tgt" "$T/ext" "$W"
export PF_INSTALLER_TEST=1
export PF_INSTALLER_ROOT=$INST
export PF_P1=$T/p1
export PF_P3=$T/p3
export PF_P4=$T/p4
export PF_LOG=$T/log
export PF_LIB=$INST/lib
export PF_TGT=$T/tgt
export PF_WORK=$W
export PF_UI=/bin/true
export PF_CHECK_INJECT=1
export PF_CHECK_START_DELAY=0
export PF_CHECK_JOB_SLEEP=30
export PF_EMMC_TARGET=install
: > "$PF_LOG"

# shellcheck disable=SC1091
. "$INST/lib/common.sh"
# shellcheck disable=SC1091
. "$INST/lib/verify.sh"
# shellcheck disable=SC1091
. "$INST/lib/check.sh"

if [ "$PF_CHECK_START" != backup-verified ]; then
    fail "default start is $PF_CHECK_START"
fi

# A stray environment value must not move the start point.
(
    PF_CHECK_START=consent
    export PF_CHECK_START
    # shellcheck disable=SC1091
    . "$INST/lib/check.sh"
    [ "$PF_CHECK_START" = backup-verified ]
) || fail "environment overrode PF_CHECK_START"

for _f in "$INST/lib/check.sh" "$INST/lib/check-job.sh" "$INST/pf-firstboot.sh"; do
    if grep -n -E 'timeout|TIMEOUT' "$_f" >/dev/null; then
        fail "timeout text in $_f"
    fi
done
if ! grep -n 'pf_copy_error_title\[\] = "Installation stopped"' \
    "$ROOT/src/installer/screens_copy.c" >/dev/null; then
    fail "error title changed"
fi

cat > "$T/tgt/install.sh" << 'EOF'
#!/bin/sh
target_describe() { printf '%s\n' 'question=q' 'risk=r'; }
target_preflight() {
    case ${PF_R3_JOB:-sleep} in
        fail-on-flag)
            _i=0
            while [ ! -f "$PF_WORK/job.release" ]; do
                _i=$((_i + 1))
                [ "$_i" -lt 200 ] || return 1
                sleep 0.05
            done
            pf_die E-21 "x" "y"
            ;;
        pass-on-flag)
            _i=0
            while [ ! -f "$PF_WORK/job.release" ]; do
                _i=$((_i + 1))
                [ "$_i" -lt 200 ] || return 1
                sleep 0.05
            done
            return 0
            ;;
        foreground)
            printf '%s\n' foreground >> "${PF_R3_MARK:?}"
            return 0
            ;;
    esac
    sleep "${PF_CHECK_JOB_SLEEP:-30}"
    return 0
}
target_apply() { return 0; }
EOF
# shellcheck disable=SC1091
. "$T/tgt/install.sh"

reset_work() {
    stop_left
    PF_CHECK_STARTED=0
    rm -rf "$W"
    mkdir -p "$W"
    export PF_WORK=$W
}

# $W is tmpfs. $T/ext is covered only by the ext4 root line.
installer_pin_work_fs tmpfs "$W"

# Not tmpfs: no job.
reset_work
PF_WORK=$T/ext
export PF_WORK
mkdir -p "$PF_WORK"
if pf_work_is_tmpfs; then
    fail "non-tmpfs fixture is tmpfs"
fi
pf_check_start || fail "non-tmpfs start returned"
if [ -f "$PF_WORK/chk.pgid" ]; then
    fail "job started off tmpfs"
fi

# No target_preflight: no job.
reset_work
unset -f target_preflight
pf_check_start || fail "missing preflight start returned"
if [ -f "$PF_WORK/chk.pgid" ]; then
    fail "job started without target_preflight"
fi
# shellcheck disable=SC1091
. "$T/tgt/install.sh"

# One job per boot. The flag is cleared so only the live group blocks a second start.
reset_work
export PF_R3_JOB=sleep
pf_check_start || fail "one-job first start"
pg1=$(cat "$PF_WORK/chk.pgid")
PF_CHECK_STARTED=0
pf_check_start || fail "one-job second start"
pg2=$(cat "$PF_WORK/chk.pgid")
if [ "$pg1" != "$pg2" ]; then
    stop_pg "$pg1"
    fail "second start launched another job"
fi
if ! kill -0 "$pg1" 2>/dev/null; then
    fail "one-job group died"
fi
pf_check_stop || fail "one-job stop"
if kill -0 "$pg1" 2>/dev/null; then
    fail "one-job stop left the group"
fi
if [ -f "$PF_WORK/chk.pgid" ] || [ -f "$PF_WORK/chk.status" ]; then
    fail "one-job stop left chk files"
fi

# Stop for the consent paint, then continue. A missing CONT leaves state T.
reset_work
pf_check_start || fail "pause start"
pg1=$(cat "$PF_WORK/chk.pgid")
sleep 0.2
pf_check_pause_for_paint || fail "pause"
_st=$(ps -o stat= -p "$pg1" 2>/dev/null | tr -d ' ')
case ${_st:-} in
    *T*) ;;
    *) fail "pause did not stop the group ($_st)" ;;
esac
if [ -f "$PF_WORK/chk.contpid" ]; then
    _cp=$(cat "$PF_WORK/chk.contpid")
    _cg=$(ps -o pgid= -p "$_cp" 2>/dev/null | tr -d ' ')
    if [ -n "${_cg:-}" ] && [ "$_cg" = "$pg1" ]; then
        fail "continue sleeper is inside the job group"
    fi
fi
pf_check_resume || fail "resume"
_st=$(ps -o stat= -p "$pg1" 2>/dev/null | tr -d ' ')
case ${_st:-gone} in
    *T*) fail "resume left the group stopped ($_st)" ;;
esac
pf_check_stop || fail "pause stop"
if kill -0 "$pg1" 2>/dev/null; then
    _st=$(ps -o stat= -p "$pg1" 2>/dev/null | tr -d ' ')
    case ${_st:-gone} in
        gone|Z|Z*) ;;
        *) fail "pause stop left the group ($_st)" ;;
    esac
fi

# The ticker must not paint before chk.joined.
reset_work
export PF_UI_LOG=$T/tick-ui.log
: > "$PF_UI_LOG"
cat > "$T/ui-log" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$PF_UI_LOG"
exit 0
EOF
chmod 755 "$T/ui-log"
export PF_UI=$T/ui-log
pf_check_start || fail "ticker start"
_i=0
_tk=0
while [ "$_i" -lt 40 ]; do
    if [ -f "$PF_WORK/chk.tick" ]; then
        _tk=$(awk '{ print $1; exit }' "$PF_WORK/chk.tick")
    fi
    if [ "${_tk:-0}" -ge 1 ]; then
        break
    fi
    _i=$((_i + 1))
    sleep 0.1
done
if [ "${_tk:-0}" -lt 1 ]; then
    fail "ticker did not advance"
fi
if [ -f "$PF_WORK/chk.paints" ]; then
    fail "ticker painted before chk.joined"
fi
if grep -q -- '--checking' "$PF_UI_LOG"; then
    fail "ticker called --checking before chk.joined"
fi
pf_check_stop || fail "ticker stop"
export PF_UI=/bin/true

# backup-verified ignores the consent head-start delay.
reset_work
export PF_CHECK_START_DELAY=5
pf_check_start || fail "fast start"
_i=0
while [ ! -f "$PF_WORK/chk.status" ] && [ "$_i" -lt 10 ]; do
    _i=$((_i + 1))
    sleep 0.1
done
if [ ! -f "$PF_WORK/chk.status" ]; then
    fail "backup-verified job slept on the head start"
fi
pf_check_stop || fail "fast stop"
export PF_CHECK_START_DELAY=0

# Yes waits out a slow job. No timer turns that into E-22.
reset_work
export PF_UI_LOG=$T/gate-ui.log
: > "$PF_UI_LOG"
export PF_UI=$T/ui-log
export PF_R3_JOB=sleep
pf_preflight_cheap() { return 0; }
pf_check_start || fail "gate start"
(
    _i=0
    while [ ! -f "$PF_WORK/chk.joined" ] && [ "$_i" -lt 50 ]; do
        _i=$((_i + 1))
        sleep 0.05
    done
    sleep 0.3
    if [ -d "$PF_WORK" ]; then
        printf 'pass\n' > "$PF_WORK/chk.result"
    fi
) &
_gw=$!
set +e
pf_consent_install_gate >"$T/gate.out" 2>"$T/gate.err"
_gr=$?
set -e
wait "$_gw" 2>/dev/null || true
if [ "$_gr" -ne 0 ]; then
    fail "slow job was not accepted ($_gr)"
fi
if grep -q 'E-22' "$T/gate.err" "$T/gate-ui.log" 2>/dev/null; then
    fail "slow job produced E-22"
fi
pf_check_stop || true
export PF_UI=/bin/true

# --- full pf_run cases -------------------------------------------------------

cat > "$T/ui-dec" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$PF_UI_LOG"
case " $* " in
    *" --consent "*)
        if [ -f "$PF_WORK/chk.status" ]; then
            cp "$PF_WORK/chk.status" "$PF_R3_STATUS"
        else
            : > "$PF_R3_STATUS"
        fi
        if [ -f "$PF_WORK/chk.pgid" ]; then
            _pg=$(cat "$PF_WORK/chk.pgid")
            _st=$(ps -o stat= -p "$_pg" 2>/dev/null | tr -d ' ')
            printf '%s\n' "$_st" > "$PF_R3_STAT"
        fi
        printf '%s\n' "DECISION ${PF_R3_UI_DECISION:-notnow}"
        ;;
esac
exit 0
EOF
chmod 755 "$T/ui-dec"

prepare_fb() {
    _root=$1
    sed '/^pf_run$/,$d' "$_root/pf-firstboot.sh" > "$T/fb.sh"
}

run_boot() {
    _mode=$1
    _order=$T/order-$_mode
    _status=$T/status-$_mode
    _statf=$T/stat-$_mode
    _uilog=$T/ui-$_mode.log
    _pgfile=$T/pg-$_mode
    : > "$_order"
    : > "$_uilog"
    rm -f "$_status" "$_statf" "$_pgfile" "$W/reboot" "$W/job.release"
    rm -rf "$W"
    mkdir -p "$W" "$T/p1/firstboot"
    # shellcheck disable=SC1091
    . "$T/fb.sh"
    PF_TGT=$T/tgt
    export PF_TGT PF_WORK=$W PF_UI_LOG=$_uilog PF_R3_STATUS=$_status \
        PF_R3_STAT=$_statf PF_UI=$T/ui-dec
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    pf_identify() { return 0; }
    pf_gate_ro() { return 0; }
    pf_layout() { return 0; }
    pf_disk_bytes() { printf '%s\n' 1000000; }
    pf_wdt_feed() { return 0; }
    pf_wdt_start_feeder() { return 0; }
    pf_wdt_disarm() { return 0; }
    pf_space_before() { return 0; }
    pf_backup() {
        printf '%s\n' backup-work >> "$_order"
        if [ -f "$PF_WORK/chk.pgid" ]; then
            printf '%s\n' start-during-backup >> "$_order"
        fi
        return 0
    }
    pf_verify_backup() { return 0; }
    pf_write_manifest() { return 0; }
    pf_marker_verify_backup() {
        if [ "${PF_R3_STALE:-}" = 1 ]; then
            printf 'fail E-21\n' > "$PF_WORK/chk.result"
            printf 'stale-token\n' > "$PF_WORK/chk.reason"
            printf '999999\n' > "$PF_WORK/chk.pgid"
        fi
        printf '%s\n' backup-block >> "$_order"
        if [ -f "$PF_WORK/chk.pgid" ]; then
            printf '%s\n' start-during-backup >> "$_order"
        fi
        if [ "$PF_R3_BACKUP" = verified ]; then
            return 0
        fi
        return 1
    }
    pf_marker_verify_firmware() {
        if [ "$PF_R3_FW" = skip ]; then
            return 0
        fi
        return 1
    }
    pf_extract() {
        printf '%s\n' extract >> "$_order"
        if [ -f "$PF_WORK/chk.pgid" ]; then
            cat "$PF_WORK/chk.pgid" > "$_pgfile"
            printf '%s\n' extract-saw-pgid >> "$_order"
            _p1=$(cat "$PF_WORK/chk.pgid")
            PF_CHECK_STARTED=0
            pf_check_start || true
            _p2=$(cat "$PF_WORK/chk.pgid")
            if [ "$_p1" != "$_p2" ]; then
                stop_pg "$_p1"
                printf '%s\n' second-start >> "$_order"
            fi
        else
            printf '%s\n' extract-no-pgid >> "$_order"
        fi
        case $PF_R3_EXTRACT in
            wait)
                _i=0
                _tk=0
                while [ "$_i" -lt 40 ]; do
                    if [ -f "$PF_WORK/chk.tick" ]; then
                        _tk=$(awk '{ print $1; exit }' "$PF_WORK/chk.tick")
                    fi
                    if [ "${_tk:-0}" -ge 1 ]; then
                        break
                    fi
                    _i=$((_i + 1))
                    sleep 0.1
                done
                if [ "${_tk:-0}" -lt 1 ]; then
                    printf '%s\n' ticker-stuck >> "$_order"
                fi
                if [ -f "$PF_WORK/chk.paints" ] || grep -q -- '--checking' "$PF_UI_LOG"; then
                    printf '%s\n' checking-before-join >> "$_order"
                fi
                ;;
            release-fail|release-pass)
                : > "$PF_WORK/job.release"
                _i=0
                while [ ! -f "$PF_WORK/chk.result" ] && [ "$_i" -lt 80 ]; do
                    _i=$((_i + 1))
                    sleep 0.05
                done
                ;;
            die)
                if [ -f "$PF_WORK/chk.pgid" ]; then
                    cat "$PF_WORK/chk.pgid" > "$_pgfile"
                fi
                pf_die E-08 "extract failed" "could not unpack"
                ;;
        esac
        printf '%s\n' extract-done >> "$_order"
        return 0
    }
    if [ "$PF_R3_TOUCH" != real ]; then
        pf_touch_or_reboot() {
            printf '%s\n' touch >> "$_order"
            if [ -f "$PF_WORK/chk.pgid" ]; then
                printf '%s\n' touch-saw-pgid >> "$_order"
            else
                printf '%s\n' touch-no-pgid >> "$_order"
            fi
            if [ "$PF_R3_EXTRACT" = touch-release ]; then
                : > "$PF_WORK/job.release"
                _i=0
                while [ ! -f "$PF_WORK/chk.result" ] && [ "$_i" -lt 80 ]; do
                    _i=$((_i + 1))
                    sleep 0.05
                done
            fi
            if [ "$PF_R3_JOB" = sleep ] && [ -f "$PF_WORK/chk.pgid" ]; then
                _i=0
                while [ ! -f "$PF_WORK/chk.status" ] && [ "$_i" -lt 40 ]; do
                    _i=$((_i + 1))
                    sleep 0.05
                done
            fi
            printf '%s\n' touch-done >> "$_order"
            return 0
        }
    fi
    pf_run
}

boot() {
    _mode=$1
    shift
    # Remaining args are NAME=value exports for the subshell.
    set +e
    (
        set -eu
        export PF_INSTALLER_TEST=1
        export PF_INSTALLER_ROOT=$INST
        export PF_WORK_DIR=$W
        export PF_WORK=$W
        export PF_P1=$T/p1
        export PF_P3=$T/p3
        export PF_P4=$T/p4
        export PF_LOG=$T/log
        export PF_SCREEN=$T/screen.txt
        export PF_TRACE_SPOOL=$T/spool.log
        export PF_EMMC_TARGET=${PF_R3_TARGET:-install}
        export PF_EMMC_DEV=$T/not-emmc
        export PF_SD_DEV=$T/not-sd
        export PF_WATCHDOG=$T/no-watchdog
        export PF_FIRMWARE_DEST=$T/fw
        export PF_CHECK_JOB_SLEEP=${PF_CHECK_JOB_SLEEP:-30}
        export PF_R3_JOB=${PF_R3_JOB:-sleep}
        export PF_R3_BACKUP=${PF_R3_BACKUP:-verified}
        export PF_R3_FW=${PF_R3_FW:-run}
        export PF_R3_EXTRACT=${PF_R3_EXTRACT:-wait}
        export PF_R3_TOUCH=${PF_R3_TOUCH:-stub}
        export PF_R3_UI_DECISION=${PF_R3_UI_DECISION:-notnow}
        export PF_CHECK_START_DELAY=${PF_CHECK_START_DELAY:-0}
        for _kv in "$@"; do
            export "$_kv"
        done
        run_boot "$_mode"
    ) >"$T/boot-$_mode.out" 2>"$T/boot-$_mode.err"
    _br=$?
    set -e
    stop_cinst_jobs
    printf '%s\n' "$_br"
}

prepare_fb "$INST"

# (a) ordering, already-verified backup, ticker quiet during extract.
export PF_R3_BACKUP=verified PF_R3_FW=run PF_R3_JOB=sleep PF_R3_EXTRACT=wait \
    PF_R3_TOUCH=stub PF_R3_TARGET=install
rc=$(boot order-verified)
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-order-verified.err" >&2 || true
    fail "verified boot rc $rc"
fi
grep -qx backup-block "$T/order-order-verified" || fail "verified backup block missing"
grep -q start-during-backup "$T/order-order-verified" && fail "start during verified backup block"
grep -qx extract-saw-pgid "$T/order-order-verified" || fail "job was not up before extract"
grep -qx touch-saw-pgid "$T/order-order-verified" || fail "job was not up before touch"
grep -q second-start "$T/order-order-verified" && fail "second start was not a no-op"
grep -q checking-before-join "$T/order-order-verified" && fail "checking paint before join"
grep -q ticker-stuck "$T/order-order-verified" && fail "ticker did not run during extract"
grep -q -- '--progress extract' "$T/ui-order-verified.log" || fail "extract progress missing"
grep -q -- '--checking' "$T/ui-order-verified.log" && fail "checking call before consent"
grep -q -- '--check-status' "$T/ui-order-verified.log" || fail "running consent missed --check-status"
pg_verified=$(cat "$T/pg-order-verified")

# (a) fresh backup path.
export PF_R3_BACKUP=fresh PF_R3_EXTRACT=plain PF_R3_JOB=sleep
rc=$(boot order-fresh)
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-order-fresh.err" >&2 || true
    fail "fresh boot rc $rc"
fi
grep -qx backup-work "$T/order-order-fresh" || fail "fresh backup work missing"
grep -q start-during-backup "$T/order-order-fresh" && fail "start during fresh backup"
grep -qx extract-saw-pgid "$T/order-order-fresh" || fail "fresh path did not start before extract"
grep -qx touch-saw-pgid "$T/order-order-fresh" || fail "fresh path did not start before touch"

# 1. Fail during extract. Extract and touch finish. Consent is never shown.
export PF_R3_BACKUP=verified PF_R3_JOB=fail-on-flag PF_R3_EXTRACT=release-fail
rc=$(boot fail-extract)
if [ "$rc" -eq 0 ]; then
    fail "fail during extract returned success"
fi
grep -qx extract-done "$T/order-fail-extract" || fail "extract did not finish before the failure"
grep -qx touch-done "$T/order-fail-extract" || fail "touch did not finish before the failure"
grep -q -- '--consent' "$T/ui-fail-extract.log" && fail "consent shown for a known-bad backup"
grep -q -- '--error E-21' "$T/ui-fail-extract.log" || fail "E-21 was not shown"
if [ -f "$W/chk.pgid" ] || [ -f "$W/chk.result" ]; then
    fail "fail-extract left chk files"
fi

# 2. Fail during touch load.
export PF_R3_JOB=fail-on-flag PF_R3_EXTRACT=touch-release
rc=$(boot fail-touch)
if [ "$rc" -eq 0 ]; then
    fail "fail during touch returned success"
fi
grep -qx extract-done "$T/order-fail-touch" || fail "extract did not finish on the touch-fail path"
grep -qx touch-done "$T/order-fail-touch" || fail "touch did not finish before E-21"
grep -q -- '--consent' "$T/ui-fail-touch.log" && fail "consent shown after touch failure"
grep -q -- '--error E-21' "$T/ui-fail-touch.log" || fail "touch-fail did not show E-21"

# 3. Pass during extract. First consent arguments already say pass.
export PF_R3_JOB=pass-on-flag PF_R3_EXTRACT=release-pass
rc=$(boot pass-extract)
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-pass-extract.err" >&2 || true
    fail "pass during extract rc $rc"
fi
grep -q -- '--check-status' "$T/ui-pass-extract.log" || fail "pass consent missed --check-status"
grep -q '^state=pass$' "$T/status-pass-extract" || fail "consent did not see state=pass"
if grep -q '^state=running$' "$T/status-pass-extract"; then
    fail "pass consent still showed running"
fi

# 4. pf_die from extract kills the group.
export PF_R3_JOB=sleep PF_R3_EXTRACT=die
rc=$(boot die-extract)
if [ "$rc" -eq 0 ]; then
    fail "extract E-08 returned success"
fi
grep -qx extract-done "$T/order-die-extract" && fail "extract continued after pf_die"
grep -q touch "$T/order-die-extract" && fail "touch ran after extract pf_die"
pg=$(cat "$T/pg-die-extract" 2>/dev/null || true)
if [ -n "${pg:-}" ] && kill -0 "$pg" 2>/dev/null; then
    _st=$(ps -o stat= -p "$pg" 2>/dev/null | tr -d ' ')
    case ${_st:-gone} in
        gone|Z|Z*) ;;
        *) fail "E-08 left the job ($_st)" ;;
    esac
fi
if ls "$W"/chk.* >/dev/null 2>&1; then
    fail "E-08 left chk files"
fi

# 5. Touch reboot in test mode (exit 75, then the trap). Group is gone.
export PF_R3_EXTRACT=plain PF_R3_TOUCH=real PF_TOUCH_FAIL=1
rc=$(boot touch-exit)
unset PF_TOUCH_FAIL
if [ ! -f "$W/reboot" ]; then
    cat "$T/boot-touch-exit.err" >&2 || true
    fail "touch reboot file missing (rc $rc)"
fi
pg=$(cat "$T/pg-touch-exit" 2>/dev/null || true)
if [ -n "${pg:-}" ] && kill -0 "$pg" 2>/dev/null; then
    fail "exit 75 left the job"
fi
if ls "$W"/chk.* >/dev/null 2>&1; then
    fail "exit 75 left chk files"
fi

# 5b. reboot -f stub sees the stop before it is invoked.
cat > "$T/bin-reboot" << 'EOF'
#!/bin/sh
{
    if [ -f "$PF_WORK/chk.pgid" ]; then
        _pg=$(cat "$PF_WORK/chk.pgid")
        if kill -0 "$_pg" 2>/dev/null; then
            printf '%s\n' job-alive
        else
            printf '%s\n' pgid-dead
        fi
    else
        printf '%s\n' pgid-gone
    fi
    printf '%s\n' "argv $*"
} >> "$PF_R3_REBOOT_LOG"
exit 0
EOF
chmod 755 "$T/bin-reboot"
mkdir -p "$T/stubbin"
mv "$T/bin-reboot" "$T/stubbin/reboot"
set +e
(
    set -eu
    export PF_INSTALLER_TEST=1
    export PF_INSTALLER_ROOT=$INST
    export PF_WORK_DIR=$W
    export PF_WORK=$W
    export PF_P1=$T/p1
    export PF_P3=$T/p3
    export PF_P4=$T/p4
    export PF_LOG=$T/log
    export PF_SCREEN=$T/screen.txt
    export PF_TRACE_SPOOL=$T/spool.log
    export PF_EMMC_TARGET=install
    export PF_TGT=$T/tgt
    export PF_R3_JOB=sleep
    export PF_CHECK_JOB_SLEEP=30
    export PF_R3_REBOOT_LOG=$T/reboot.log
    export PATH=$T/stubbin:$PATH
    # shellcheck disable=SC1091
    . "$T/fb.sh"
    PF_TGT=$T/tgt
    export PF_TGT
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    pf_wdt_disarm() { return 0; }
    pf_wdt_feed() { return 0; }
    pf_touch_load() { return 1; }
    pf_die() { printf '%s\n' "died $1" >> "$PF_R3_REBOOT_LOG"; exit 75; }
    rm -rf "$W"
    mkdir -p "$W" "$T/p1/firstboot"
    rm -f "$T/p1/firstboot/touch.reboot" "$T/reboot.log"
    if [ "$(command -v reboot)" != "$T/stubbin/reboot" ]; then
        printf '%s\n' 'reboot-not-stub' >> "$T/reboot.log"
        exit 1
    fi
    # The mounts pin is visible only in test mode. Start the job, then
    # drop test mode so this path calls reboot -f.
    pf_check_start || exit 1
    unset PF_INSTALLER_TEST
    pf_touch_or_reboot
) >"$T/reboot.out" 2>"$T/reboot.err"
rc=$?
set -e
if [ "$rc" -ne 75 ] && [ "$rc" -ne 0 ]; then
    cat "$T/reboot.err" >&2 || true
    fail "reboot stub rc $rc"
fi
grep -qx pgid-gone "$T/reboot.log" || fail "reboot ran before the job was stopped"
grep -qx 'argv -f' "$T/reboot.log" || fail "reboot was not -f"
grep -q job-alive "$T/reboot.log" && fail "reboot saw a live job"
if ls "$W"/chk.* >/dev/null 2>&1; then
    fail "reboot path left chk files"
fi

# Plain exit 137 still stops the group via the exit trap.
reset_work
export PF_R3_JOB=sleep
set +e
(
    set -eu
    export PF_INSTALLER_TEST=1 PF_INSTALLER_ROOT=$INST PF_WORK=$W PF_WORK_DIR=$W
    export PF_P1=$T/p1 PF_P3=$T/p3 PF_P4=$T/p4 PF_LOG=$T/log
    export PF_TGT=$T/tgt PF_R3_JOB=sleep PF_CHECK_JOB_SLEEP=30
    export PF_SCREEN=$T/screen.txt PF_TRACE_SPOOL=$T/spool.log
    # shellcheck disable=SC1091
    . "$T/fb.sh"
    PF_TGT=$T/tgt
    export PF_TGT
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    pf_check_start || exit 1
    cat "$PF_WORK/chk.pgid" > "$T/pg-exit137"
    exit 137
) >"$T/exit137.out" 2>"$T/exit137.err"
rc=$?
set -e
if [ "$rc" -ne 137 ]; then
    fail "exit 137 became $rc"
fi
pg=$(cat "$T/pg-exit137")
if kill -0 "$pg" 2>/dev/null; then
    fail "exit 137 left the job"
fi
if ls "$W"/chk.* >/dev/null 2>&1; then
    fail "exit 137 left chk files"
fi

# 6. Later boot skips extract. Consent hint data is a low percent.
export PF_R3_BACKUP=verified PF_R3_FW=skip PF_R3_JOB=sleep PF_R3_EXTRACT=plain \
    PF_R3_TOUCH=stub PF_TOUCH_FAIL=
rc=$(boot later-boot)
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-later-boot.err" >&2 || true
    fail "later boot rc $rc"
fi
grep -qx extract-saw-pgid "$T/order-later-boot" && fail "extract ran on a later boot"
grep -qx touch-saw-pgid "$T/order-later-boot" || fail "later boot did not start before touch"
grep -q -- '--check-status' "$T/ui-later-boot.log" || fail "later boot missed --check-status"
pct=$(awk -F= '$1=="pct" { print $2; exit }' "$T/status-later-boot")
if [ -z "${pct:-}" ] || [ "$pct" -ge 15 ]; then
    fail "later boot percent is ${pct:-missing}"
fi

# 5. Stale chk.* planted before the start, in this new process, are ignored.
export PF_R3_STALE=1 PF_R3_JOB=sleep PF_R3_FW=run PF_R3_EXTRACT=plain \
    PF_R3_BACKUP=verified PF_R3_TOUCH=stub
rc=$(boot stale-boot)
unset PF_R3_STALE
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-stale-boot.err" >&2 || true
    fail "stale boot died on an old result (rc $rc)"
fi
grep -q -- '--consent' "$T/ui-stale-boot.log" || fail "stale boot skipped consent"
grep -q -- '--error E-21' "$T/ui-stale-boot.log" && fail "stale E-21 was honored"
if [ -f "$W/chk.reason" ] && grep -q stale-token "$W/chk.reason"; then
    fail "stale reason survived"
fi
if [ -f "$T/pg-stale-boot" ] && [ "$(cat "$T/pg-stale-boot")" = 999999 ]; then
    fail "stale pgid was kept"
fi

# (g) After a wipe like a fresh tmpfs, the next boot starts a new job.
rm -rf "$W"
mkdir -p "$W"
export PF_R3_JOB=sleep PF_R3_EXTRACT=plain PF_R3_FW=run PF_R3_BACKUP=verified
rc=$(boot second-boot)
if [ "$rc" -ne 0 ]; then
    fail "second boot rc $rc"
fi
grep -qx extract-saw-pgid "$T/order-second-boot" || fail "second boot did not start"
pg2=$(cat "$T/pg-second-boot")
if [ "$pg2" = "$pg_verified" ]; then
    fail "second boot reused the first job id"
fi

# (b) Skip path does not start a job. none.sh defines target_preflight.
export PF_R3_TARGET=none PF_R3_JOB=sleep PF_R3_EXTRACT=plain
rc=$(boot none-path)
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-none-path.err" >&2 || true
    fail "none path rc $rc"
fi
grep -q extract-saw-pgid "$T/order-none-path" && fail "skip path started a job"
grep -q touch-saw-pgid "$T/order-none-path" && fail "skip path started a job before touch"
grep -q -- '--consent' "$T/ui-none-path.log" && fail "skip path reached consent"
if [ -f "$W/chk.pgid" ]; then
    fail "skip path left a job file"
fi

# (e) No job: consent passes no --check-status, and Yes checks in the foreground.
export PF_R3_TARGET=install
set +e
(
    set -eu
    export PF_INSTALLER_TEST=1 PF_INSTALLER_ROOT=$INST PF_WORK=$W PF_WORK_DIR=$W
    export PF_P1=$T/p1 PF_P3=$T/p3 PF_P4=$T/p4 PF_LOG=$T/log
    export PF_TGT=$T/tgt PF_R3_JOB=foreground PF_UI=$T/ui-dec
    export PF_UI_LOG=$T/ui-foreground.log PF_R3_STATUS=$T/status-foreground
    export PF_R3_STAT=$T/stat-foreground PF_R3_UI_DECISION=install
    export PF_SCREEN=$T/screen.txt PF_TRACE_SPOOL=$T/spool.log
    export PF_EMMC_TARGET=install PF_INSTALLER_DECISION=install
    export PF_R3_MARK=$T/fg.mark
    rm -rf "$W"
    mkdir -p "$W"
    : > "$PF_LOG"
    : > "$PF_UI_LOG"
    : > "$PF_R3_MARK"
    # shellcheck disable=SC1091
    . "$T/fb.sh"
    PF_TGT=$T/tgt
    export PF_TGT
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    pf_preflight_cheap() { return 0; }
    pf_consent
    grep -q foreground "$PF_R3_MARK"
) >"$T/foreground.out" 2>"$T/foreground.err"
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    cat "$T/foreground.err" >&2 || true
    fail "foreground yes rc $rc"
fi
if grep -q -- '--check-status' "$T/ui-foreground.log"; then
    fail "consent started a job when none was running"
fi
if ! grep -q foreground "$T/fg.mark"; then
    fail "Yes did not run the foreground check"
fi

# (e) A job that is already running is passed through.
reset_work
export PF_R3_JOB=sleep PF_UI_LOG=$T/ui-prestart.log PF_R3_STATUS=$T/status-prestart \
    PF_R3_STAT=$T/stat-prestart PF_R3_UI_DECISION=notnow PF_UI=$T/ui-dec
: > "$PF_UI_LOG"
set +e
(
    set -eu
    export PF_INSTALLER_TEST=1 PF_INSTALLER_ROOT=$INST PF_WORK=$W PF_WORK_DIR=$W
    export PF_P1=$T/p1 PF_P3=$T/p3 PF_P4=$T/p4 PF_LOG=$T/log
    export PF_TGT=$T/tgt PF_R3_JOB=sleep PF_CHECK_JOB_SLEEP=30
    export PF_UI=$T/ui-dec PF_UI_LOG=$T/ui-prestart.log
    export PF_R3_STATUS=$T/status-prestart PF_R3_STAT=$T/stat-prestart
    export PF_R3_UI_DECISION=notnow
    export PF_SCREEN=$T/screen.txt PF_TRACE_SPOOL=$T/spool.log
    # shellcheck disable=SC1091
    . "$T/fb.sh"
    PF_TGT=$T/tgt
    export PF_TGT
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    pf_check_start || exit 1
    sleep 0.2
    pf_consent
    if [ -f "$W/chk.pgid" ]; then
        exit 1
    fi
) >"$T/prestart.out" 2>"$T/prestart.err"
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    cat "$T/prestart.err" >&2 || true
    fail "pre-started consent rc $rc"
fi
grep -q -- '--check-status' "$T/ui-prestart.log" || fail "pre-started job was not passed"
_st=$(cat "$T/stat-prestart" 2>/dev/null || true)
case $_st in
    *T*) ;;
    *) fail "consent paint did not stop the running job ($_st)" ;;
esac

# 9. PF_CHECK_START=consent reproduces the old start, including the head start.
CINST=$T/cinst
rm -rf "$CINST"
cp -a "$INST" "$CINST"
sed -i 's/^PF_CHECK_START=backup-verified$/PF_CHECK_START=consent/' "$CINST/lib/check.sh"
grep -q '^PF_CHECK_START=consent$' "$CINST/lib/check.sh" || fail "could not flip PF_CHECK_START"
prepare_fb "$CINST"
INST=$CINST
export PF_CHECK_START_DELAY=0 PF_R3_BACKUP=verified PF_R3_FW=run PF_R3_JOB=sleep \
    PF_R3_EXTRACT=plain PF_R3_TOUCH=stub PF_R3_TARGET=install
rc=$(boot consent-mode)
INST=${PF_INSTALLER_ROOT:-$ROOT/image/installer}
if [ "$rc" -ne 0 ]; then
    cat "$T/boot-consent-mode.err" >&2 || true
    fail "consent-mode boot rc $rc"
fi
grep -q extract-saw-pgid "$T/order-consent-mode" && fail "consent mode started before extract"
grep -q touch-saw-pgid "$T/order-consent-mode" && fail "consent mode started before touch"
grep -q -- '--check-status' "$T/ui-consent-mode.log" || fail "consent mode did not start at consent"
grep -q -- '--checking' "$T/ui-consent-mode.log" && fail "consent mode painted checking early"

# Head start exists only in consent mode.
set +e
(
    set -eu
    export PF_INSTALLER_TEST=1 PF_INSTALLER_ROOT=$CINST
    export PF_LIB=$CINST/lib PF_TGT=$T/tgt PF_WORK=$W PF_P3=$T/p3 PF_LOG=$T/log
    export PF_CHECK_START_DELAY=1 PF_R3_JOB=sleep PF_CHECK_JOB_SLEEP=30
    export PF_UI=/bin/true
    rm -rf "$W"
    mkdir -p "$W"
    # shellcheck disable=SC1091
    . "$CINST/lib/common.sh"
    # shellcheck disable=SC1091
    . "$CINST/lib/verify.sh"
    # shellcheck disable=SC1091
    . "$CINST/lib/check.sh"
    # shellcheck disable=SC1091
    . "$T/tgt/install.sh"
    [ "$PF_CHECK_START" = consent ]
    pf_check_start || exit 1
    sleep 0.3
    if [ -f "$PF_WORK/chk.status" ]; then
        printf '%s\n' too-soon
        exit 1
    fi
    _i=0
    while [ ! -f "$PF_WORK/chk.status" ] && [ "$_i" -lt 25 ]; do
        _i=$((_i + 1))
        sleep 0.1
    done
    if [ ! -f "$PF_WORK/chk.status" ]; then
        printf '%s\n' no-status
        exit 1
    fi
    pf_check_stop || true
) >"$T/head.out" 2>"$T/head.err"
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    cat "$T/head.out" "$T/head.err" >&2 || true
    fail "consent head start rc $rc"
fi
stop_cinst_jobs

stop_left
_left=$(cinst_job_pids || true)
if [ -n "$_left" ]; then
    fail "check-job.sh still running: $_left"
fi

if [ "${PF_CHECK_RECORD:-}" = 1 ]; then
    mkdir -p "$(dirname "$NOTE")"
    {
        printf '%s\n' 'order verified: backup-block, start, extract, touch, consent'
        printf '%s\n' 'order fresh: backup-work, start, extract, touch, consent'
        printf '%s\n' 'order later-boot: backup-block, start, touch (extract skipped), consent pct<15'
        printf '%s\n' 'order consent-mode: extract, touch, then start at consent'
    } >> "$NOTE"
fi

printf '%s\n' "test_checking_r3 ok"
