#!/bin/sh
# Commit a trial eMMC boot after the UI is healthy, or record a rollback
# when the command line has pf_rollback=1. altbootcmd clears
# upgrade_available, so that boot has pf_try=0. One fw_setenv call. The
# floor and pending_issued_at move before that env write on a pf_try=1
# commit, so a crash never leaves the floor behind the running build. A
# remaining window is floor ahead of env: the trial is still running and
# a later rollback leaves the floor at the failed build. bad_build is
# pending_build when that number is newer than the build now running.
# A matching regular rollback_ack clears rollback_notice even on a quiet
# boot. The image copy is /usr/lib/pf1007/pf-update-commit.sh. Path and
# timing overrides apply only when PF_UPDATE_TEST=1 and this file is not
# that copy.
set -eu

IMAGE_COPY=/usr/lib/pf1007/pf-update-commit.sh
_self=$0
if command -v readlink >/dev/null 2>&1; then
    _self=$(readlink -f "$0" 2>/dev/null || echo "$0")
fi

CMDLINE=/proc/cmdline
HEALTHY=/run/pf1007/pf1007-ui.healthy
INPUT_ROOT=/sys/class/input
NET=/sys/class/net/wlan0
PIDOF=pidof
FW_SETENV=/usr/sbin/fw_setenv
FW_PRINTENV=/usr/sbin/fw_printenv
REBOOT=reboot
SYNC=sync
FLOOR_DIR=/data/var/lib/pf1007
# Notice and pending_build are root-owned. The UI directory only loses
# apply.attempts and a stale rollback_ack, and only when that directory
# itself is not a symlink. rm -f of a symlink removes the link.
NOTICE_DIR=/data/var/lib/pf1007
UPDATE_DIR=/data/update
BUILD_FILE=/etc/pf1007-build
POLL_S=2
GIVEUP_S=1200
BOOTLIMIT=3

if [ "${PF_UPDATE_TEST:-}" = 1 ] && [ "$_self" != "$IMAGE_COPY" ]; then
    if [ -n "${PF_UPDATE_CMDLINE:-}" ]; then CMDLINE=$PF_UPDATE_CMDLINE; fi
    if [ -n "${PF_UPDATE_HEALTHY:-}" ]; then HEALTHY=$PF_UPDATE_HEALTHY; fi
    if [ -n "${PF_UPDATE_INPUT:-}" ]; then INPUT_ROOT=$PF_UPDATE_INPUT; fi
    if [ -n "${PF_UPDATE_NET:-}" ]; then NET=$PF_UPDATE_NET; fi
    if [ -n "${PF_UPDATE_PIDOF:-}" ]; then PIDOF=$PF_UPDATE_PIDOF; fi
    if [ -n "${PF_UPDATE_FW_SETENV:-}" ]; then FW_SETENV=$PF_UPDATE_FW_SETENV; fi
    if [ -n "${PF_UPDATE_FW_PRINTENV:-}" ]; then FW_PRINTENV=$PF_UPDATE_FW_PRINTENV; fi
    if [ -n "${PF_UPDATE_REBOOT:-}" ]; then REBOOT=$PF_UPDATE_REBOOT; fi
    if [ -n "${PF_UPDATE_SYNC:-}" ]; then SYNC=$PF_UPDATE_SYNC; fi
    if [ -n "${PF_UPDATE_FLOOR_DIR:-}" ]; then FLOOR_DIR=$PF_UPDATE_FLOOR_DIR; fi
    if [ -n "${PF_UPDATE_NOTICE_DIR:-}" ]; then NOTICE_DIR=$PF_UPDATE_NOTICE_DIR; fi
    if [ -n "${PF_UPDATE_UPDATE_DIR:-}" ]; then UPDATE_DIR=$PF_UPDATE_UPDATE_DIR; fi
    if [ -n "${PF_UPDATE_BUILD_FILE:-}" ]; then BUILD_FILE=$PF_UPDATE_BUILD_FILE; fi
    if [ -n "${PF_UPDATE_POLL_S:-}" ]; then POLL_S=$PF_UPDATE_POLL_S; fi
    if [ -n "${PF_UPDATE_GIVEUP_S:-}" ]; then GIVEUP_S=$PF_UPDATE_GIVEUP_S; fi
fi

pf_update_has_token() {
    _line=$(cat "$1" 2>/dev/null || true)
    for _w in $_line; do
        if [ "$_w" = "$2" ]; then
            return 0
        fi
    done
    return 1
}

pf_update_ready() {
    _found=0
    _e=
    _n=
    if [ ! -f "$HEALTHY" ]; then
        return 1
    fi
    if [ ! -e "$NET" ]; then
        return 1
    fi
    if ! "$PIDOF" wpa_supplicant >/dev/null 2>&1; then
        return 1
    fi
    for _e in "$INPUT_ROOT"/event*; do
        if [ ! -f "$_e/device/name" ]; then
            continue
        fi
        _n=$(cat "$_e/device/name" 2>/dev/null || true)
        if [ "$_n" = silead_ts ]; then
            _found=1
        fi
    done
    [ "$_found" = 1 ]
}

pf_update_canon() {
    _b=$1
    case "$_b" in
        ""|*[!0-9]*) return 1 ;;
    esac
    case "$_b" in
        0*)
            if [ "$_b" != 0 ]; then
                return 1
            fi
            ;;
    esac
    _len=${#_b}
    if [ "$_len" -gt 10 ]; then
        return 1
    fi
    if [ "$_len" -eq 10 ]; then
        _first=$(printf '%s\n%s\n' "$_b" 4294967295 | LC_ALL=C sort | head -n 1)
        if [ "$_first" != "$_b" ]; then
            return 1
        fi
    fi
    printf '%s\n' "$_b"
}

pf_update_build_num() {
    _raw=
    if [ ! -f "$BUILD_FILE" ]; then
        return 1
    fi
    _raw=$(awk -F= '$1 == "PF_BUILD_NUM" { print $2; exit }' "$BUILD_FILE")
    pf_update_canon "$_raw"
}

# Canonical decimal, 0 .. 2^63-1. Length, then C byte order at 19 digits.
pf_update_canon64() {
    _b=$1
    case "$_b" in
        ""|*[!0-9]*) return 1 ;;
    esac
    case "$_b" in
        0*)
            if [ "$_b" != 0 ]; then
                return 1
            fi
            ;;
    esac
    _len=${#_b}
    if [ "$_len" -gt 19 ]; then
        return 1
    fi
    if [ "$_len" -eq 19 ]; then
        _first=$(printf '%s\n%s\n' "$_b" 9223372036854775807 | LC_ALL=C sort | head -n 1)
        if [ "$_first" != "$_b" ]; then
            return 1
        fi
    fi
    printf '%s\n' "$_b"
}

# Longer digit strings are larger. Same length uses C byte order.
pf_update_greater() {
    _ga=$1
    _gb=$2
    _gla=${#_ga}
    _glb=${#_gb}
    if [ "$_gla" -gt "$_glb" ]; then
        return 0
    fi
    if [ "$_gla" -lt "$_glb" ]; then
        return 1
    fi
    _top=$(printf '%s\n%s\n' "$_ga" "$_gb" | LC_ALL=C sort | tail -n 1)
    [ "$_top" = "$_ga" ] && [ "$_ga" != "$_gb" ]
}

# Healthy trial commit only. A missing or corrupt stored value is not a
# reason to install a pending number, except a missing file, which is 0.
# 0 is not installed. An equal or smaller pending value is left unmoved.
pf_update_move_issued() {
    _pendf=$NOTICE_DIR/pending_issued_at
    _curf=$FLOOR_DIR/update.issued_at
    _pv=
    _cv=0
    _rawi=
    if [ ! -f "$_pendf" ]; then
        return 0
    fi
    _rawi=$(tr -d '\r' < "$_pendf")
    if ! _pv=$(pf_update_canon64 "$_rawi"); then
        return 0
    fi
    if [ "$_pv" = 0 ]; then
        return 0
    fi
    if [ -f "$_curf" ]; then
        _rawi=$(tr -d '\r' < "$_curf")
        if ! _cv=$(pf_update_canon64 "$_rawi"); then
            return 0
        fi
    fi
    if pf_update_greater "$_pv" "$_cv"; then
        pf_update_atomic "$FLOOR_DIR" update.issued_at "$_pv"
    fi
}

pf_update_pending() {
    _pf=$NOTICE_DIR/pending_build
    _pr=
    if [ ! -f "$_pf" ]; then
        return 1
    fi
    _pr=$(tr -d '\r' < "$_pf")
    pf_update_canon "$_pr"
}

pf_update_atomic() {
    if [ -L "$1" ] || [ -L "$1/$2" ] || [ -L "$1/$2.tmp" ]; then
        echo "refusing symlink write" >&2
        return 1
    fi
    mkdir -p "$1"
    printf '%s\n' "$3" > "$1/$2.tmp"
    mv -f "$1/$2.tmp" "$1/$2"
}

# $2 is a call-site label. It is not a path.
pf_update_clear_attempts() {
    if [ -L "$1" ]; then
        echo "refusing attempts reset: directory is a symlink" >&2
        return 0
    fi
    rm -f "$1/apply.attempts"
}

pf_update_clear_ack() {
    if [ -L "$1" ]; then
        echo "refusing ack removal: directory is a symlink" >&2
        return 0
    fi
    rm -f "$1/rollback_ack"
}

# Matching regular canonical ack dismisses the floor notice. A symlink
# or FIFO ack is ignored (test -f is false for a FIFO, and the FIFO is
# never opened for reading). A stale, mismatching, oversized, or
# non-canonical regular ack is removed. Size is checked before the
# read (at most 16 bytes) and the read itself is timeout 2 head -c 17.
pf_update_consume_ack() {
    _notice=$NOTICE_DIR/rollback_notice
    _ack=$UPDATE_DIR/rollback_ack
    _nv=
    _av=
    _raw=
    _sz=
    _got=
    if [ -L "$NOTICE_DIR" ] || [ -L "$UPDATE_DIR" ]; then
        return 0
    fi
    if [ -L "$_notice" ] || [ ! -f "$_notice" ]; then
        if [ ! -L "$_ack" ] && [ -f "$_ack" ]; then
            rm -f "$_ack"
        fi
        return 0
    fi
    _raw=$(tr -d '\r' < "$_notice")
    if ! _nv=$(pf_update_canon "$_raw"); then
        return 0
    fi
    if [ -L "$_ack" ]; then
        return 0
    fi
    if [ ! -f "$_ack" ]; then
        return 0
    fi
    # mutation-anchor: ack-size-bound
    _sz=$(stat -c %s -- "$_ack" 2>/dev/null) || _sz=
    case "$_sz" in
        ''|*[!0-9]*)
            rm -f "$_ack"
            return 0
            ;;
    esac
    if [ "$_sz" -gt 16 ]; then
        rm -f "$_ack"
        return 0
    fi
    _got=$(timeout 2 head -c 17 -- "$_ack" && printf .) || {
        rm -f "$_ack"
        return 0
    }
    _raw=${_got%.}
    if [ "${#_raw}" -gt 16 ]; then
        rm -f "$_ack"
        return 0
    fi
    _raw=$(printf '%s' "$_raw" | tr -d '\r')
    # mutation-anchor: ack-size-bound-end
    if ! _av=$(pf_update_canon "$_raw"); then
        rm -f "$_ack"
        return 0
    fi
    if [ "$_av" = "$_nv" ]; then
        # mutation-anchor: commit-ack-clears-notice
        rm -f "$_notice" "$_ack"
        # mutation-anchor: commit-ack-clears-notice-end
    else
        rm -f "$_ack"
    fi
}

pf_update_env_val() {
    _name=$1
    _blob=$2
    printf '%s\n' "$_blob" | awk -F= -v n="$_name" '$1 == n { print substr($0, length(n) + 2); exit }'
}

# Trial give-up only. Reboot when U-Boot would still count this boot.
# bootlimit is 3 in image/boot/boot-emmc.cmd: counts 1, 2, 3, then rollback.
# Unreadable values do not reboot.
pf_update_maybe_reboot() {
    _env=
    _ua=
    _bc=
    if ! _env=$("$FW_PRINTENV" 2>/dev/null); then
        echo "give-up: fw_printenv failed" >&2
        return 0
    fi
    _ua=$(pf_update_env_val upgrade_available "$_env")
    _bc=$(pf_update_env_val bootcount "$_env")
    if [ "$_ua" != 1 ]; then
        echo "give-up: upgrade_available is not 1" >&2
        return 0
    fi
    if ! _bc=$(pf_update_canon "$_bc"); then
        echo "give-up: bootcount unreadable" >&2
        return 0
    fi
    # mutation-anchor: giveup-bootcount-bound
    if [ "$_bc" -ge "$BOOTLIMIT" ]; then
        echo "give-up: bootcount at limit" >&2
        return 0
    fi
    # mutation-anchor: giveup-bootcount-bound-end
    # mutation-anchor: giveup-reboot
    "$SYNC"
    "$REBOOT" -f
    # mutation-anchor: giveup-reboot-end
}

_try=0
_roll=0
if pf_update_has_token "$CMDLINE" pf_try=1; then
    _try=1
fi
if pf_update_has_token "$CMDLINE" pf_rollback=1; then
    _roll=1
fi
pf_update_consume_ack
if [ "$_try" = 0 ] && [ "$_roll" = 0 ]; then
    exit 0
fi

_start=$(date +%s)
while ! pf_update_ready; do
    _now=$(date +%s)
    if [ $((_now - _start)) -ge "$GIVEUP_S" ]; then
        if [ "$_try" = 1 ] && [ "$_roll" != 1 ]; then
            pf_update_maybe_reboot
        fi
        exit 0
    fi
    sleep "$POLL_S"
done

if ! _build=$(pf_update_build_num); then
    exit 0
fi

if [ "$_try" = 1 ]; then
    pf_update_atomic "$FLOOR_DIR" update.floor "$_build"
    pf_update_move_issued
fi

# mutation-anchor: health-commit
"$FW_SETENV" -s - << EOF
$(
    if [ "$_try" = 1 ]; then
        printf '%s\n' "upgrade_available 0" "bootcount 0"
    fi
    if [ "$_roll" = 1 ]; then
        printf '%s\n' "rollback 0"
    fi
)
EOF
# mutation-anchor: health-commit-end
if [ "$_try" = 1 ]; then
    pf_update_clear_attempts "$UPDATE_DIR" commit
fi
if [ "$_roll" = 1 ]; then
    pf_update_clear_ack "$UPDATE_DIR"
    pf_update_atomic "$NOTICE_DIR" rollback_notice "$_build"
    if _pend=$(pf_update_pending) && pf_update_greater "$_pend" "$_build"; then
        pf_update_atomic "$FLOOR_DIR" bad_build "$_pend"
    fi
    pf_update_clear_attempts "$UPDATE_DIR" rollback
fi
rm -f "$NOTICE_DIR/pending_build" "$NOTICE_DIR/pending_issued_at"
