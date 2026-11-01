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
# CONNECTED or DISCONNECTED stops that pid only when the process checks match.
#
# The host test runs a copy with these lines substituted.

# ASCII classes for the ifname check. The device locale must not widen them.
LC_ALL=C
export LC_ALL
PATH=/sbin:/usr/sbin:/bin:/usr/bin
export PATH
RUN_DIR=/run
PROC=/proc
S=/usr/share/pf1007/udhcpc.script
L=/run/pf1007-wpa-action.log
BB_EXE=/bin/busybox
ROOT_UID=0
STOP_POLLS=3
UPTIME=/proc/uptime
LOG_MAX=65536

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

# Numeric owner uid from stat, or return 1.
file_uid() {
    uid=$(stat -c %u -- "$1" 2>/dev/null) || return 1
    case $uid in
        ''|*[!0-9]*) return 1 ;;
    esac
    printf '%s\n' "$uid"
}

# Print a normalized pid (>= 2), or return 1 and print nothing.
# The read is at most 32 bytes. 1..7 digits, not numeric 0 or 1.
# A symlink, a non-regular file, or a non-root owner is not a pid.
read_pid() {
    pf=$1
    if [ -L "$pf" ] || [ ! -f "$pf" ]; then
        return 1
    fi
    owner=$(file_uid "$pf") || return 1
    [ "$owner" = "$ROOT_UID" ] || return 1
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

# comm is udhcpc, cmdline names the pidfile, every Uid field is root,
# and exe is the busybox path or that path with " (deleted)".
# exe_deleted is 1 when the deleted form matched.
same_udhcpc() {
    cfile=$PROC/$1/comm
    afile=$PROC/$1/cmdline
    sfile=$PROC/$1/status
    efile=$PROC/$1/exe
    [ -f "$cfile" ] && [ -r "$cfile" ] || return 1
    [ -f "$afile" ] && [ -r "$afile" ] || return 1
    [ -r "$sfile" ] || return 1
    comm=
    IFS= read -r comm < "$cfile" || true
    [ "$comm" = "udhcpc" ] || return 1
    tr '\000' '\n' < "$afile" | grep -F -x -q -e "$2" || return 1
    uidline=
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
            Uid:*) uidline=$line; break ;;
        esac
    done < "$sfile"
    [ -n "$uidline" ] || return 1
    rest=${uidline#Uid:}
    set -f
    # shellcheck disable=SC2086
    set -- $rest
    set +f
    [ "$#" -ge 4 ] || return 1
    [ "$1" = "$ROOT_UID" ] || return 1
    [ "$2" = "$ROOT_UID" ] || return 1
    [ "$3" = "$ROOT_UID" ] || return 1
    [ "$4" = "$ROOT_UID" ] || return 1
    exe=$(readlink "$efile" 2>/dev/null) || return 1
    if [ "$exe" = "$BB_EXE" ]; then
        exe_deleted=0
        return 0
    fi
    if [ "$exe" = "$BB_EXE (deleted)" ]; then
        exe_deleted=1
        return 0
    fi
    return 1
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
    exe_deleted=0
    if ! same_udhcpc "$pid" "$pidf"; then
        rm -f "$pidf"
        return 0
    fi
    if [ "$exe_deleted" -eq 1 ]; then
        printf '%s udhcpc %s exe deleted\n' "$(stamp)" "$pid" >> "$LOGF"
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
    # Re-read the process so a recycled pid is not signaled.
    if same_udhcpc "$pid" "$pidf"; then
        env kill -s KILL "$pid" 2>/dev/null || kill -s KILL "$pid" 2>/dev/null || true
    fi
    rm -f "$pidf"
}

stamp() {
    cut -d ' ' -f 1 "$UPTIME" 2>/dev/null || true
}

# Decide LOGF once. A symlink, a non-regular file, or a foreign owner is
# refused. A root-owned regular file larger than LOG_MAX bytes is truncated
# in place. A missing file is created in a subshell so this umask stays put.
open_log() {
    LOGF=/dev/null
    if [ -L "$L" ]; then
        return
    fi
    if [ -e "$L" ]; then
        if [ ! -f "$L" ]; then
            return
        fi
    else
        ( umask 077; : >> "$L" ) || true
        if [ -L "$L" ] || [ ! -f "$L" ]; then
            return
        fi
    fi
    owner=$(file_uid "$L") || return
    if [ "$owner" != "$ROOT_UID" ]; then
        return
    fi
    bytes=$(stat -c %s -- "$L" 2>/dev/null) || return
    case $bytes in
        ''|*[!0-9]*) return ;;
    esac
    if [ "$bytes" -gt "$LOG_MAX" ]; then
        : > "$L" || return
        printf '%s log truncated\n' "$(stamp)" >> "$L"
    fi
    LOGF=$L
}

case ${2:-} in
    CONNECTED|DISCONNECTED) ;;
    *) exit 0 ;;
esac

open_log

if ! valid_ifname "${1:-}"; then
    printf '%s bad ifname\n' "$(stamp)" >> "$LOGF"
    exit 0
fi

PIDF=$RUN_DIR/pf1007-udhcpc.$1.pid

# udhcpc builds the hook environment (interface, ip, subnet, router, dns).
# Children inherit only the fixed PATH and LC_ALL=C.
case "$2" in
    CONNECTED)
        printf '%s CONNECTED %s\n' "$(stamp)" "$1" >> "$LOGF"
        stop_udhcpc "$PIDF"
        # -b: daemonize after the first lease or after -t discovers, and keep
        # renewing or retrying. -q and -n are omitted; both would exit.
        env -i PATH="$PATH" LC_ALL=C udhcpc -i "$1" -s "$S" -p "$PIDF" -t 5 -b >> "$LOGF" 2>&1
        printf 'udhcpc rc=%s\n' "$?" >> "$LOGF"
        ;;
    DISCONNECTED)
        printf '%s DISCONNECTED %s\n' "$(stamp)" "$1" >> "$LOGF"
        stop_udhcpc "$PIDF"
        env -i PATH="$PATH" LC_ALL=C interface="$1" "$S" deconfig >> "$LOGF" 2>&1
        ;;
esac
exit 0
