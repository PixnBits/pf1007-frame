#!/bin/sh
# Proposed wpa_cli -a action script for PF1007 Frame.
# Source file: sdboot/stage2/wpa-action.sh
# Source sha256: 150538d64e67cb1b61ccadefef01fdafff7012b1ef39f0e71549a791a40ee705
# Behavior change: the device script runs
#   udhcpc -i "$ifname" -s /usr/share/pf1007/udhcpc.script -q -n -t 5
# which takes one lease and exits (-q), or exits when none arrives (-n),
# so the address stays on the interface past the lease and is never renewed.
# This script starts one long-running udhcpc (no -q, no -n, with -b and a
# pidfile). BusyBox 1.35 blocks until the first lease or five discovers, then
# daemonizes and keeps renewing, or retries when no lease arrives. The next
# CONNECTED or DISCONNECTED stops that pid only, after comm and argv match.
#
# PF_WPA_ACTION_TEST=1 selects PF_RUN_DIR, PF_PROC, PF_UDHCPC_SCRIPT, and
# PF_WPA_ACTION_LOG. Outside test mode those overrides are ignored.
# Test mode refuses to run unless PF_RUN_DIR and PF_PROC are set.
# PF_UDHCPC_STOP_POLLS (1..30) changes only the stop-wait iterations, and
# only in test mode. Each iteration sleeps one second. The default is 3.

# ASCII classes for the ifname check. The device locale must not widen them.
LC_ALL=C
export LC_ALL

if [ "${PF_WPA_ACTION_TEST:-}" = "1" ]; then
    if [ -z "${PF_RUN_DIR:-}" ] || [ -z "${PF_PROC:-}" ]; then
        echo "wpa-action: test mode requires PF_RUN_DIR and PF_PROC" >&2
        exit 1
    fi
    RUN_DIR=$PF_RUN_DIR
    PROC=$PF_PROC
    S=${PF_UDHCPC_SCRIPT:-/usr/share/pf1007/udhcpc.script}
    L=${PF_WPA_ACTION_LOG:-/tmp/wpa-action.log}
    STOP_POLLS=3
    case ${PF_UDHCPC_STOP_POLLS:-} in
        [1-9]|[1-2][0-9]|30) STOP_POLLS=$PF_UDHCPC_STOP_POLLS ;;
    esac
else
    # Fixed device paths. Environment overrides are ignored here.
    RUN_DIR=/run
    PROC=/proc
    S=/usr/share/pf1007/udhcpc.script
    L=/tmp/wpa-action.log
    STOP_POLLS=3
fi

# 1..15 chars: a letter, then letters or digits. wlan0 matches.
valid_ifname() {
    name=$1
    n=${#name}
    [ "$n" -ge 1 ] && [ "$n" -le 15 ] || return 1
    rest=$name
    pos=0
    while [ -n "$rest" ]; do
        c=${rest%"${rest#?}"}
        if [ "$pos" -eq 0 ]; then
            case "$c" in
                [a-z]) ;;
                *) return 1 ;;
            esac
        else
            case "$c" in
                [a-z]|[0-9]) ;;
                *) return 1 ;;
            esac
        fi
        rest=${rest#?}
        pos=$((pos + 1))
    done
    return 0
}

# Print a normalized pid (>= 2), or return 1 and print nothing.
# The read is at most 32 bytes. 1..7 digits, not numeric 0 or 1.
read_pid() {
    pf=$1
    if [ -L "$pf" ] || [ ! -f "$pf" ]; then
        return 1
    fi
    # Translate NUL before the shell sees it, so a truncated read cannot
    # look like a short decimal pid.
    raw=$(dd if="$pf" bs=32 count=1 2>/dev/null | tr '\000' 'x' || true)
    case "$raw" in
        ''|*[!0-9]*) return 1 ;;
    esac
    n=${#raw}
    if [ "$n" -lt 1 ] || [ "$n" -gt 7 ]; then
        return 1
    fi
    norm=$raw
    while [ "${norm#0}" != "$norm" ]; do
        norm=${norm#0}
    done
    [ -n "$norm" ] || norm=0
    case "$norm" in
        0|1) return 1 ;;
    esac
    printf '%s\n' "$norm"
}

# comm is exactly udhcpc, and one NUL-separated argv field is the pidfile path.
same_udhcpc() {
    cfile=$PROC/$1/comm
    afile=$PROC/$1/cmdline
    [ -f "$cfile" ] && [ -r "$cfile" ] || return 1
    [ -f "$afile" ] && [ -r "$afile" ] || return 1
    comm=
    IFS= read -r comm < "$cfile" || true
    [ "$comm" = "udhcpc" ] || return 1
    tr '\000' '\n' < "$afile" | grep -F -x -q -e "$2"
}

# External kill: the shell builtin does not search PATH, so a host test
# cannot stub it. BusyBox kill on the device is the external one env finds;
# the builtin is the fallback if env cannot run one.
stop_udhcpc() {
    pidf=$1
    if [ ! -e "$pidf" ] && [ ! -L "$pidf" ]; then
        return 0
    fi
    pid=$(read_pid "$pidf") || pid=
    if [ -z "$pid" ]; then
        rm -f "$pidf"
        return 0
    fi
    if ! same_udhcpc "$pid" "$pidf"; then
        rm -f "$pidf"
        return 0
    fi
    env kill -s TERM "$pid" 2>/dev/null || kill -s TERM "$pid" 2>/dev/null || true
    i=0
    while [ "$i" -lt "$STOP_POLLS" ]; do
        if ! same_udhcpc "$pid" "$pidf"; then
            break
        fi
        sleep 1
        i=$((i + 1))
    done
    # Re-read comm and cmdline so a recycled pid is not signaled.
    if same_udhcpc "$pid" "$pidf"; then
        env kill -s KILL "$pid" 2>/dev/null || kill -s KILL "$pid" 2>/dev/null || true
    fi
    rm -f "$pidf"
}

stamp() {
    cut -d ' ' -f 1 /proc/uptime 2>/dev/null || true
}

case ${2:-} in
    CONNECTED|DISCONNECTED) ;;
    *) exit 0 ;;
esac

if ! valid_ifname "${1:-}"; then
    printf '%s bad ifname\n' "$(stamp)" >> "$L"
    exit 0
fi

PIDF=$RUN_DIR/pf1007-udhcpc.$1.pid

case "$2" in
    CONNECTED)
        printf '%s CONNECTED %s\n' "$(stamp)" "$1" >> "$L"
        stop_udhcpc "$PIDF"
        # -b: daemonize after the first lease or after -t discovers, and keep
        # renewing or retrying. -q and -n are omitted; both would exit.
        udhcpc -i "$1" -s "$S" -p "$PIDF" -t 5 -b >> "$L" 2>&1
        printf 'udhcpc rc=%s\n' "$?" >> "$L"
        ;;
    DISCONNECTED)
        printf '%s DISCONNECTED %s\n' "$(stamp)" "$1" >> "$L"
        stop_udhcpc "$PIDF"
        interface="$1" "$S" deconfig >> "$L" 2>&1
        ;;
esac
exit 0
