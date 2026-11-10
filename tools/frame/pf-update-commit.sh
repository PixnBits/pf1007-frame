#!/bin/sh
# Commit a trial eMMC boot after the UI is healthy, or record a rollback
# when the command line has pf_rollback=1. altbootcmd clears
# upgrade_available, so that boot has pf_try=0. One fw_setenv call. The
# floor moves only on a pf_try=1 commit. bad_build is pending_build when
# that number is newer than the build now running.
# The image copy is /usr/lib/pf1007/pf-update-commit.sh. Path and timing
# overrides apply only when PF_UPDATE_TEST=1 and this file is not that copy.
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
FLOOR_DIR=/data/var/lib/pf1007
NOTICE_DIR=/data/update
BUILD_FILE=/etc/pf1007-build
POLL_S=2
GIVEUP_S=1200

if [ "${PF_UPDATE_TEST:-}" = 1 ] && [ "$_self" != "$IMAGE_COPY" ]; then
    if [ -n "${PF_UPDATE_CMDLINE:-}" ]; then CMDLINE=$PF_UPDATE_CMDLINE; fi
    if [ -n "${PF_UPDATE_HEALTHY:-}" ]; then HEALTHY=$PF_UPDATE_HEALTHY; fi
    if [ -n "${PF_UPDATE_INPUT:-}" ]; then INPUT_ROOT=$PF_UPDATE_INPUT; fi
    if [ -n "${PF_UPDATE_NET:-}" ]; then NET=$PF_UPDATE_NET; fi
    if [ -n "${PF_UPDATE_PIDOF:-}" ]; then PIDOF=$PF_UPDATE_PIDOF; fi
    if [ -n "${PF_UPDATE_FW_SETENV:-}" ]; then FW_SETENV=$PF_UPDATE_FW_SETENV; fi
    if [ -n "${PF_UPDATE_FLOOR_DIR:-}" ]; then FLOOR_DIR=$PF_UPDATE_FLOOR_DIR; fi
    if [ -n "${PF_UPDATE_NOTICE_DIR:-}" ]; then NOTICE_DIR=$PF_UPDATE_NOTICE_DIR; fi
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
    mkdir -p "$1"
    printf '%s\n' "$3" > "$1/$2.tmp"
    mv -f "$1/$2.tmp" "$1/$2"
}

_try=0
_roll=0
if pf_update_has_token "$CMDLINE" pf_try=1; then
    _try=1
fi
if pf_update_has_token "$CMDLINE" pf_rollback=1; then
    _roll=1
fi
if [ "$_try" = 0 ] && [ "$_roll" = 0 ]; then
    exit 0
fi

_start=$(date +%s)
while ! pf_update_ready; do
    _now=$(date +%s)
    if [ $((_now - _start)) -ge "$GIVEUP_S" ]; then
        exit 0
    fi
    sleep "$POLL_S"
done

if ! _build=$(pf_update_build_num); then
    exit 0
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
    pf_update_atomic "$FLOOR_DIR" update.floor "$_build"
fi
if [ "$_roll" = 1 ]; then
    pf_update_atomic "$NOTICE_DIR" rollback_notice "$_build"
    if _pend=$(pf_update_pending) && pf_update_greater "$_pend" "$_build"; then
        pf_update_atomic "$FLOOR_DIR" bad_build "$_pend"
    fi
fi
rm -f "$NOTICE_DIR/pending_build"
