#!/bin/sh
# Health-commit checks with a copied script. PF_UPDATE_TEST=1 is required
# before any path override is honored. The image path is not installed here.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../../.." && pwd)
SRC=$ROOT/tools/frame/pf-update-commit.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/update-commit.XXXXXX")
trap 'rm -rf "$T"' EXIT
cp "$SRC" "$T/pf-update-commit.sh"
chmod 755 "$T/pf-update-commit.sh"
COPY=$T/pf-update-commit.sh

if ! grep -q '/usr/lib/pf1007/pf-update-commit.sh' "$SRC"; then
    echo "image copy path is not guarded" >&2
    exit 1
fi
if ! grep -q 'mutation-anchor: health-commit' "$SRC"; then
    echo "health-commit anchor missing" >&2
    exit 1
fi
awk '
    index($0, "# mutation-anchor: health-commit-end") { inside = 0; next }
    index($0, "# mutation-anchor: health-commit") && !index($0, "-end") { inside = 1; next }
    inside && index($0, "FW_SETENV") { found = 1 }
    END { exit found ? 0 : 1 }
' "$COPY" || {
    echo "health-commit anchor does not wrap fw_setenv" >&2
    exit 1
}

ready_world() {
    _d=$1
    mkdir -p "$_d/input/event0/device" "$_d/input/event1/device" "$_d/net/wlan0" "$_d/floor" "$_d/notice"
    printf '%s\n' silead_ts > "$_d/input/event0/device/name"
    printf '%s\n' other > "$_d/input/event1/device/name"
    : > "$_d/healthy"
    printf '%s\n' 'PF_BUILD_NUM=12' > "$_d/build"
    cat > "$_d/pidof" << EOF
#!/bin/sh
if [ -f "$_d/wpa-up" ]; then
    exit 0
fi
exit 1
EOF
    chmod 755 "$_d/pidof"
    cat > "$_d/fw_setenv" << EOF
#!/bin/sh
printf '%s\n' "ARGS \$*" >> "$_d/fw.log"
if [ "\$1" = "-s" ]; then
    cat >> "$_d/fw.log"
fi
printf '%s\n' END >> "$_d/fw.log"
exit 0
EOF
    chmod 755 "$_d/fw_setenv"
    : > "$_d/wpa-up"
}

run_copy() {
    _d=$1
    shift
    env PF_UPDATE_TEST=1 \
        PF_UPDATE_CMDLINE="$_d/cmdline" \
        PF_UPDATE_HEALTHY="$_d/healthy" \
        PF_UPDATE_INPUT="$_d/input" \
        PF_UPDATE_NET="$_d/net/wlan0" \
        PF_UPDATE_PIDOF="$_d/pidof" \
        PF_UPDATE_FW_SETENV="$_d/fw_setenv" \
        PF_UPDATE_FLOOR_DIR="$_d/floor" \
        PF_UPDATE_NOTICE_DIR="$_d/notice" \
        PF_UPDATE_BUILD_FILE="$_d/build" \
        PF_UPDATE_POLL_S="${PF_POLL:-2}" \
        PF_UPDATE_GIVEUP_S="${PF_GIVE:-1200}" \
        "$@" \
        "$COPY"
}

# Not a trial boot: no fw_setenv, even when the machine looks healthy.
# A pending build from an earlier apply stays until a real commit or rollback.
d=$T/nottry
ready_world "$d"
printf '%s\n' "pf_try=0 pf_slot=a" > "$d/cmdline"
printf '%s\n' 30 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "pf_try=0 wrote the environment" >&2
    exit 1
fi
if [ "$(cat "$d/notice/pending_build")" != 30 ]; then
    echo "pf_try=0 removed pending_build" >&2
    exit 1
fi

d=$T/fallback
ready_world "$d"
printf '%s\n' "pf_try=fallback pf_slot=b" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "pf_try=fallback wrote the environment" >&2
    exit 1
fi

d=$T/absent
ready_world "$d"
printf '%s\n' "pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "missing pf_try wrote the environment" >&2
    exit 1
fi

d=$T/prefix
ready_world "$d"
printf '%s\n' "pf_try=10 pf_try=1extra" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "pf_try prefix matched" >&2
    exit 1
fi

# Overrides are ignored unless PF_UPDATE_TEST=1. Host cmdline is not a trial.
if ! tr ' ' '\n' < /proc/cmdline | grep -qx 'pf_try=1'; then
    d=$T/noguard
    ready_world "$d"
    printf '%s\n' "pf_try=1 pf_slot=a" > "$d/cmdline"
    env -u PF_UPDATE_TEST \
        PF_UPDATE_CMDLINE="$d/cmdline" \
        PF_UPDATE_HEALTHY="$d/healthy" \
        PF_UPDATE_INPUT="$d/input" \
        PF_UPDATE_NET="$d/net/wlan0" \
        PF_UPDATE_PIDOF="$d/pidof" \
        PF_UPDATE_FW_SETENV="$d/fw_setenv" \
        PF_UPDATE_FLOOR_DIR="$d/floor" \
        PF_UPDATE_NOTICE_DIR="$d/notice" \
        PF_UPDATE_BUILD_FILE="$d/build" \
        PF_UPDATE_POLL_S=1 \
        PF_UPDATE_GIVEUP_S=0 \
        "$COPY"
    if [ -s "$d/fw.log" ]; then
        echo "overrides applied without PF_UPDATE_TEST" >&2
        exit 1
    fi
fi

# Missing touch, wlan0, or wpa: give up immediately and do not commit.
d=$T/nowlan
ready_world "$d"
rmdir "$d/net/wlan0" 2>/dev/null || true
rm -rf "$d/net"
mkdir -p "$d/net"
printf '%s\n' "pf_try=1 pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "missing wlan0 committed" >&2
    exit 1
fi

d=$T/notouch
ready_world "$d"
printf '%s\n' other > "$d/input/event0/device/name"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "missing touch committed" >&2
    exit 1
fi

d=$T/nowpa
ready_world "$d"
rm -f "$d/wpa-up"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "missing wpa_supplicant committed" >&2
    exit 1
fi

# Healthy file appears after the first poll.
d=$T/late
ready_world "$d"
rm -f "$d/healthy" "$d/wpa-up"
printf '%s\n' "pf_try=1 pf_slot=b" > "$d/cmdline"
PF_POLL=1 PF_GIVE=8 run_copy "$d" &
_pid=$!
sleep 1
: > "$d/healthy"
: > "$d/wpa-up"
wait "$_pid"
if [ "$(grep -c '^END$' "$d/fw.log")" != 1 ]; then
    echo "late healthy fw_setenv count" >&2
    cat "$d/fw.log" >&2
    exit 1
fi
grep -q 'upgrade_available 0' "$d/fw.log"
grep -q 'bootcount 0' "$d/fw.log"
if [ "$(cat "$d/floor/update.floor")" != 12 ]; then
    echo "floor is not the running build" >&2
    exit 1
fi
if [ -e "$d/floor/update.floor.tmp" ] || [ -e "$d/notice/rollback_notice" ]; then
    echo "late success left rollback state" >&2
    exit 1
fi

# Success on an already-healthy boot is one fw_setenv -s call and an atomic floor.
d=$T/ok
ready_world "$d"
printf '%s\n' "pf_try=1 pf_slot=a" > "$d/cmdline"
printf '%s\n' 99 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(grep -c '^END$' "$d/fw.log")" != 1 ]; then
    echo "success called fw_setenv more than once" >&2
    cat "$d/fw.log" >&2
    exit 1
fi
grep -q '^ARGS -s -$' "$d/fw.log"
if grep -q rollback "$d/fw.log"; then
    echo "success mentioned rollback" >&2
    exit 1
fi
if [ "$(cat "$d/floor/update.floor")" != 12 ]; then
    echo "success floor mismatch" >&2
    exit 1
fi
if [ -e "$d/notice/pending_build" ] || [ -e "$d/floor/bad_build" ] || [ -e "$d/notice/rollback_notice" ]; then
    echo "success left pending, bad_build, or a notice" >&2
    exit 1
fi

# A non-decimal build does not commit and leaves pending_build in place.
d=$T/badbuild
ready_world "$d"
printf '%s\n' 'PF_BUILD_NUM=01' > "$d/build"
printf '%s\n' "pf_try=1" > "$d/cmdline"
printf '%s\n' 100 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "non-decimal build committed" >&2
    exit 1
fi
if [ -e "$d/notice/rollback_notice" ] || [ "$(cat "$d/notice/pending_build")" != 100 ]; then
    echo "bad build touched rollback files" >&2
    exit 1
fi

# Both tokens: one fw_setenv covers the commit and rollback=0.
# bad_build is the pending build, which is newer and a different length.
d=$T/both
ready_world "$d"
printf '%s\n' "pf_try=1 pf_rollback=1 pf_slot=a" > "$d/cmdline"
printf '%s\n' 20 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(grep -c '^END$' "$d/fw.log")" != 1 ]; then
    echo "both-tokens fw_setenv count" >&2
    cat "$d/fw.log" >&2
    exit 1
fi
grep -q '^ARGS -s -$' "$d/fw.log"
grep -q '^upgrade_available 0$' "$d/fw.log"
grep -q '^bootcount 0$' "$d/fw.log"
grep -q '^rollback 0$' "$d/fw.log"
if grep -q '^ARGS rollback' "$d/fw.log"; then
    echo "both-tokens used a second fw_setenv" >&2
    exit 1
fi
if [ "$(cat "$d/notice/rollback_notice")" != 12 ]; then
    echo "both-tokens notice mismatch" >&2
    exit 1
fi
if [ "$(cat "$d/floor/bad_build")" != 20 ]; then
    echo "both-tokens bad_build mismatch" >&2
    exit 1
fi
if [ "$(cat "$d/floor/update.floor")" != 12 ]; then
    echo "both-tokens floor mismatch" >&2
    exit 1
fi
if [ -e "$d/notice/pending_build" ]; then
    echo "both-tokens left pending_build" >&2
    exit 1
fi

# Rolled-back boot: pf_try=0 pf_rollback=1. Notice, bad_build from pending,
# one fw_setenv that only clears rollback, floor unchanged.
d=$T/rolled
ready_world "$d"
printf '%s\n' 4 > "$d/floor/update.floor"
printf '%s\n' "pf_try=0 pf_rollback=1 pf_slot=a" > "$d/cmdline"
printf '%s\n' 100 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(grep -c '^END$' "$d/fw.log")" != 1 ]; then
    echo "rolled-back fw_setenv count" >&2
    cat "$d/fw.log" >&2
    exit 1
fi
grep -q '^ARGS -s -$' "$d/fw.log"
grep -q '^rollback 0$' "$d/fw.log"
if grep -q upgrade_available "$d/fw.log" || grep -q bootcount "$d/fw.log"; then
    echo "rolled-back boot changed trial variables" >&2
    cat "$d/fw.log" >&2
    exit 1
fi
if [ "$(cat "$d/notice/rollback_notice")" != 12 ]; then
    echo "rolled-back notice mismatch" >&2
    exit 1
fi
if [ "$(cat "$d/floor/bad_build")" != 100 ]; then
    echo "rolled-back bad_build mismatch" >&2
    exit 1
fi
if [ "$(cat "$d/floor/update.floor")" != 4 ]; then
    echo "rolled-back boot moved the floor" >&2
    exit 1
fi
if [ -e "$d/notice/pending_build" ] || [ -e "$d/floor/update.floor.tmp" ]; then
    echo "rolled-back boot left pending or a floor temp" >&2
    exit 1
fi

# Unusable pending_build: still notice and clear rollback, no bad_build.
skip_pending() {
    _name=$1
    _body=$2
    _have=$3
    d=$T/skip-$_name
    ready_world "$d"
    printf '%s\n' 4 > "$d/floor/update.floor"
    printf '%s\n' "pf_try=0 pf_rollback=1" > "$d/cmdline"
    if [ "$_have" = 1 ]; then
        printf '%s' "$_body" > "$d/notice/pending_build"
    fi
    PF_POLL=1 PF_GIVE=0 run_copy "$d"
    if [ "$(grep -c '^END$' "$d/fw.log")" != 1 ]; then
        echo "skip $_name fw count" >&2
        cat "$d/fw.log" >&2
        exit 1
    fi
    grep -q '^rollback 0$' "$d/fw.log"
    if grep -q upgrade_available "$d/fw.log" || grep -q bootcount "$d/fw.log"; then
        echo "skip $_name changed trial variables" >&2
        exit 1
    fi
    if [ "$(cat "$d/notice/rollback_notice")" != 12 ]; then
        echo "skip $_name notice" >&2
        exit 1
    fi
    if [ -e "$d/floor/bad_build" ]; then
        echo "skip $_name wrote bad_build ($(cat "$d/floor/bad_build"))" >&2
        exit 1
    fi
    if [ "$(cat "$d/floor/update.floor")" != 4 ]; then
        echo "skip $_name moved the floor" >&2
        exit 1
    fi
    if [ -e "$d/notice/pending_build" ]; then
        echo "skip $_name left pending_build" >&2
        exit 1
    fi
}

skip_pending missing '' 0
skip_pending abc 'abc' 1
skip_pending leadzero '01' 1
skip_pending equal '12' 1
skip_pending older '11' 1
skip_pending trail '12x' 1
skip_pending empty '' 1
skip_pending toobig '4294967296' 1
skip_pending space ' 30' 1

# Give up before the UI is healthy: no env write, no notice, pending stays.
d=$T/roll-sick
ready_world "$d"
rm -f "$d/healthy"
printf '%s\n' 4 > "$d/floor/update.floor"
printf '%s\n' "pf_try=0 pf_rollback=1" > "$d/cmdline"
printf '%s\n' 100 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ] || [ -e "$d/notice/rollback_notice" ] || [ -e "$d/floor/bad_build" ]; then
    echo "unhealthy rollback wrote state" >&2
    exit 1
fi
if [ "$(cat "$d/notice/pending_build")" != 100 ] || [ "$(cat "$d/floor/update.floor")" != 4 ]; then
    echo "unhealthy rollback changed pending or the floor" >&2
    exit 1
fi

# A bad running build on a rolled-back boot writes nothing.
d=$T/roll-badbuild
ready_world "$d"
printf '%s\n' 'PF_BUILD_NUM=01' > "$d/build"
printf '%s\n' "pf_rollback=1" > "$d/cmdline"
printf '%s\n' 100 > "$d/notice/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ] || [ -e "$d/notice/rollback_notice" ]; then
    echo "bad running build recorded a rollback" >&2
    exit 1
fi
if [ "$(cat "$d/notice/pending_build")" != 100 ]; then
    echo "bad running build removed pending_build" >&2
    exit 1
fi

echo "update-commit ok"
