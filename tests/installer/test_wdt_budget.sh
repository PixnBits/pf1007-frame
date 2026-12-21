#!/bin/sh
# 16s watchdog budget through the production feed and sleep helpers.
# Fake clock file. No hardware and no wall-clock wait.
# tools/check_installer_mutations.sh replaces pf_wdt_feed with an
# open/write/close. That reversion must fail this script.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/wdt.sh"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/identify.sh"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
export PF_INSTALLER_TEST=1
export PF_TRACE_SPOOL=$work/spool.log
export PF_WATCHDOG=$work/watchdog
export PF_WDT_META=$work/meta
export PF_WDT_CLOCK=$work/clock
export PF_SYSFS=$work/sys
export PF_PROC=$work/proc
: > "$PF_WATCHDOG"
printf '0\n' > "$PF_WDT_CLOCK"
mkdir -p "$PF_SYSFS/block" "$PF_PROC"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

wall_ok() {
    _dt=$(($2 - $1))
    if [ "$_dt" -ge 10 ]; then
        fail "virtual wait took ${_dt}s of wall time"
    fi
}

pf_wdt_feed || fail "feed failed"
if [ "$PF_WDT_HELD" != 1 ]; then
    fail "feed did not hold the fd"
fi
pf_wdt_fd_held || fail "fd 3 is not open"

# 16s with no refresh must fail. The fd stays open; only the clock moves.
if pf_wdt_elapse 16; then
    fail "16s gap was accepted"
fi

# A fed 20s wait stays inside the budget and does not sleep for real.
printf '0\n' > "$PF_WDT_CLOCK"
pf_wdt_mark_feed
_t0=$(date +%s)
pf_sleep 20 || fail "fed 20s sleep failed"
_t1=$(date +%s)
[ "$(cat "$PF_WDT_CLOCK")" = 20 ] || fail "clock $(cat "$PF_WDT_CLOCK") want 20"
wall_ok "$_t0" "$_t1"
pf_wdt_fd_held || fail "fd dropped during fed sleep"

# Two 15s resolves, card never appears. Each second feeds, so the budget
# holds. This does not claim a real card was missing.
printf '0\n' > "$PF_WDT_CLOCK"
pf_wdt_mark_feed
export PF_MMC_WAIT_S=15
_t0=$(date +%s)
if pf_resolve_mmc_wait 1c0f000.mmc SD; then
    fail "absent SD resolved"
fi
if pf_resolve_mmc_wait 1c11000.mmc MMC; then
    fail "absent eMMC resolved"
fi
_t1=$(date +%s)
[ "$(cat "$PF_WDT_CLOCK")" = 30 ] || fail "mmc clock $(cat "$PF_WDT_CLOCK") want 30"
wall_ok "$_t0" "$_t1"
grep -q 'step=resolve ' "$PF_TRACE_SPOOL" || fail "resolve attempts were not logged"

# Closing the held fd is the r3 open/write/close. The budget check must reject it.
if ! (
    exec 3>&-
    if pf_wdt_gap_ok; then
        exit 1
    fi
    exit 0
); then
    fail "closed fd was still a hold"
fi

grep -q 'k' "$PF_WATCHDOG" || fail "no keepalive written"
pf_wdt_disarm || fail "disarm failed"
tail -n 1 "$PF_WATCHDOG" | grep -q '^V$' || fail "disarm did not write V"
if pf_wdt_fd_held; then
    fail "fd still open after disarm"
fi

echo "test_wdt_budget ok"
