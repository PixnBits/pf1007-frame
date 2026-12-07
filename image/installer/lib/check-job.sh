#!/bin/sh
# Background backup check. Logs stay in $PF_WORK. No card writes.
set -eu
if [ -z "${PF_LIB:-}" ] || [ -z "${PF_WORK:-}" ] || [ -z "${PF_TGT:-}" ]; then
    exit 1
fi
# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/backup.sh"
# shellcheck disable=SC1091
. "$PF_LIB/verify.sh"
# shellcheck disable=SC1091
. "$PF_LIB/check.sh"
# shellcheck disable=SC1091
. "$PF_TGT/install.sh"

pf_log() {
    printf '%s\n' "$*" >> "$PF_WORK/chk.reason"
}
pf_trace() {
    :
}
pf_trace_persist() {
    return 0
}
pf_marker_write() {
    return 0
}
pf_report_write() {
    return 0
}
pf_die() {
    printf '%s\n' "$*" >> "$PF_WORK/chk.reason"
    _jd=${1:-E-22}
    case $_jd in
        E-21|E-21.*) _jd=E-21 ;;
        E-22|E-22.*) _jd=E-22 ;;
        *) _jd=E-22 ;;
    esac
    PF_VERIFY_CODE=$_jd
    export PF_VERIFY_CODE
    printf 'fail %s\n' "$_jd" > "$PF_WORK/chk.result.tmp"
    mv -f "$PF_WORK/chk.result.tmp" "$PF_WORK/chk.result"
    pf_checking_final fail "$_jd"
    exit 1
}

# The 2 second head start belongs to the consent-1 start only. When the job
# starts after the backup is verified, consent-1 is minutes later and the
# sleep would only steal time from the check.
# mutation-anchor: check-headstart
if [ "$PF_CHECK_START" = consent ]; then
    _delay=2
    if pf_is_test && [ -n "${PF_CHECK_START_DELAY:-}" ]; then
        _delay=$PF_CHECK_START_DELAY
    fi
    sleep "$_delay"
fi
# mutation-anchor: check-headstart-end
pf_checking_init
pf_checking_ticker_start
_rc=0
target_preflight || _rc=1
pf_checking_ticker_stop || true
if [ "$_rc" -eq 0 ]; then
    printf 'pass\n' > "$PF_WORK/chk.result.tmp"
    mv -f "$PF_WORK/chk.result.tmp" "$PF_WORK/chk.result"
    pf_checking_final pass
else
    _code=${PF_VERIFY_CODE:-E-22}
    case $_code in
        E-21|E-22) ;;
        *) _code=E-22 ;;
    esac
    printf 'fail %s\n' "$_code" > "$PF_WORK/chk.result.tmp"
    mv -f "$PF_WORK/chk.result.tmp" "$PF_WORK/chk.result"
    pf_checking_final fail "$_code"
fi
exit 0
