# shellcheck shell=sh
# shellcheck disable=SC3020
# One open watchdog fd for the whole first-boot run, including the error hold.
#
# sunxi (linux-6.12.113 drivers/watchdog/sunxi_wdt.c) max timeout is 16s and
# WDIOF_MAGICCLOSE is set. watchdog_dev.c stops the timer on close only after
# a write that contains 'V' (nowayout is off in linux-AM.config). A close
# without 'V' leaves the hardware running and, because sunxi sets no
# max_hw_heartbeat_ms, the kernel worker stops pinging.
#
# CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y and OPEN_TIMEOUT=0: if the bootloader
# already started the timer, the kernel pings it until the first userspace
# open. That open makes the watchdog active. This file keeps the fd and feeds
# it. It does not open unless it will hold the fd.
#
# E-14 is unsupported. sunxi does not advertise WDIOF_CARDRESET, bootstatus
# stays 0, and CONFIG_WATCHDOG_SYSFS is off. Opening only to read bootstatus
# would arm the timer. No environment flag is treated as a reset.
#
# The pf_hwboot deadman in init is a separate held fd. Firstboot must not
# start it (single-open device).

PF_WDT_BUDGET=${PF_WDT_BUDGET:-16}
PF_WDT_HELD=${PF_WDT_HELD:-0}
PF_WDT_PID=${PF_WDT_PID:-}

pf_wdt_now() {
    if [ -n "${PF_WDT_CLOCK:-}" ]; then
        cat "$PF_WDT_CLOCK" 2>/dev/null || printf '0\n'
        return 0
    fi
    if [ -r /proc/uptime ]; then
        cut -d. -f1 /proc/uptime 2>/dev/null || printf '0\n'
        return 0
    fi
    printf '0\n'
}

pf_wdt_last() {
    if [ -n "${PF_WDT_LAST:-}" ]; then
        printf '%s\n' "$PF_WDT_LAST"
        return 0
    fi
    if [ -n "${PF_WDT_META:-}" ] && [ -f "$PF_WDT_META" ]; then
        cat "$PF_WDT_META"
        return 0
    fi
    printf '0\n'
}

pf_wdt_mark_feed() {
    _now=$(pf_wdt_now)
    PF_WDT_LAST=$_now
    export PF_WDT_LAST
    if [ -n "${PF_WDT_META:-}" ]; then
        printf '%s\n' "$_now" > "$PF_WDT_META"
        if command -v pf_fsync_file >/dev/null 2>&1; then
            pf_fsync_file "$PF_WDT_META" || true
        fi
    fi
}

pf_wdt_fd_held() {
    # Do not write the fd here. A write of any byte clears the magic-close
    # bit, and a closed fd makes the shell report a redirection error.
    [ -e /proc/self/fd/3 ]
}

# mutation-anchor: wdt-feed-held
pf_wdt_feed() {
    _dev=${PF_WATCHDOG:-/dev/watchdog}
    if [ "$PF_WDT_HELD" != 1 ]; then
        if [ ! -e "$_dev" ]; then
            return 0
        fi
        if ! exec 3>"$_dev"; then
            return 0
        fi
        PF_WDT_HELD=1
        export PF_WDT_HELD
    fi
    if ! printf 'k\n' >&3; then
        return 1
    fi
    pf_wdt_mark_feed
    return 0
}
# mutation-anchor: wdt-feed-held-end

# Gap since the last held-fd feed. Fails when the fd was closed (the r3
# open/write/close) or when virtual time moved by the budget with no feed.
pf_wdt_gap_ok() {
    if [ -z "${PF_WDT_CLOCK:-}" ]; then
        return 0
    fi
    if ! pf_wdt_fd_held; then
        printf 'wdt fd not held\n' >&2
        return 1
    fi
    _now=$(pf_wdt_now)
    _last=$(pf_wdt_last)
    _gap=$((_now - _last))
    if [ "$_gap" -ge "$PF_WDT_BUDGET" ]; then
        printf 'wdt gap %s\n' "$_gap" >&2
        return 1
    fi
    return 0
}

# Move the fake clock without feeding. Used to prove a long unfed wait fails.
pf_wdt_elapse() {
    _add=$1
    if [ -z "${PF_WDT_CLOCK:-}" ]; then
        return 0
    fi
    _now=$(pf_wdt_now)
    printf '%s\n' $((_now + _add)) > "$PF_WDT_CLOCK"
    pf_wdt_gap_ok
}

pf_sleep() {
    _sec=$1
    case "$_sec" in
        ''|*[!0-9]*) _sec=0 ;;
    esac
    if [ -n "${PF_WDT_CLOCK:-}" ]; then
        if [ "$PF_WDT_HELD" != 1 ]; then
            pf_wdt_feed || return 1
            if [ "$PF_WDT_HELD" != 1 ]; then
                printf 'wdt feed did not hold fd\n' >&2
                return 1
            fi
        fi
        _left=$_sec
        while [ "$_left" -gt 0 ]; do
            _step=4
            if [ "$_left" -lt 4 ]; then
                _step=$_left
            fi
            _now=$(pf_wdt_now)
            printf '%s\n' $((_now + _step)) > "$PF_WDT_CLOCK"
            if ! pf_wdt_gap_ok; then
                return 1
            fi
            if ! pf_wdt_feed; then
                return 1
            fi
            _left=$((_left - _step))
        done
        return 0
    fi
    _left=$_sec
    while [ "$_left" -gt 0 ]; do
        _step=4
        if [ "$_left" -lt 4 ]; then
            _step=$_left
        fi
        sleep "$_step"
        pf_wdt_feed || true
        _left=$((_left - _step))
    done
}

pf_wdt_note_bootstatus() {
    if command -v pf_trace >/dev/null 2>&1; then
        pf_trace wdt-bootstatus unsupported
    fi
    return 0
}

pf_wdt_start_feeder() {
    pf_wdt_feed || true
    if [ "$PF_WDT_HELD" != 1 ]; then
        if command -v pf_trace >/dev/null 2>&1; then
            pf_trace wdt-open "not-held"
        fi
        return 0
    fi
    if command -v pf_trace >/dev/null 2>&1; then
        pf_trace wdt-open held
    fi
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        return 0
    fi
    if [ -n "${PF_WDT_CLOCK:-}" ]; then
        return 0
    fi
    if [ -n "${PF_WDT_PID:-}" ]; then
        return 0
    fi
    _stop=${PF_WDT_STOP:-/tmp/pf-wdt-stop}
    rm -f "$_stop"
    (
        while [ ! -f "$_stop" ]; do
            sleep 4
            printf 'k\n' >&3 || exit 0
        done
    ) &
    PF_WDT_PID=$!
    export PF_WDT_PID
}

# Stop the feeder, write V, then close. The child's dup must be gone before
# the last close, and it must not write 'k' after V (a later write clears the
# magic bit).
pf_wdt_disarm() {
    if [ -n "${PF_WDT_PID:-}" ]; then
        kill "$PF_WDT_PID" 2>/dev/null || true
        wait "$PF_WDT_PID" 2>/dev/null || true
        PF_WDT_PID=
        export PF_WDT_PID
    fi
    if [ -n "${PF_WDT_STOP:-}" ]; then
        : > "$PF_WDT_STOP" 2>/dev/null || true
    fi
    if [ "${PF_WDT_HELD:-0}" = 1 ]; then
        printf 'V\n' >&3 || true
        exec 3>&- || true
        PF_WDT_HELD=0
        export PF_WDT_HELD
    fi
}
