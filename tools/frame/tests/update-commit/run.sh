#!/bin/sh
# Health-commit checks with a copied script. PF_UPDATE_TEST=1 is required
# before any path override is honored. The image path is not installed here.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
SRC=$ROOT/tools/frame/pf-update-commit.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/update-commit.XXXXXX")
pf_tmp_register "$T"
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
if ! grep -qx 'NOTICE_DIR=/data/var/lib/pf1007' "$SRC"; then
    echo "notice dir is not the floor directory" >&2
    exit 1
fi

ready_world() {
    _d=$1
    mkdir -p "$_d/input/event0/device" "$_d/input/event1/device" "$_d/net/wlan0" \
        "$_d/floor" "$_d/notice" "$_d/update"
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
if [ -f "$_d/floor/update.floor" ]; then
    printf '%s\n' FLOOR_AT_ENV >> "$_d/fw.log"
else
    printf '%s\n' FLOOR_MISSING_AT_ENV >> "$_d/fw.log"
fi
if [ "\$1" = "-s" ]; then
    cat >> "$_d/fw.log"
fi
printf '%s\n' END >> "$_d/fw.log"
exit 0
EOF
    chmod 755 "$_d/fw_setenv"
    cat > "$_d/fw_printenv" << EOF
#!/bin/sh
echo "give-up: fw_printenv failed" >&2
exit 1
EOF
    chmod 755 "$_d/fw_printenv"
    cat > "$_d/sync" << EOF
#!/bin/sh
printf '%s\n' sync >> "$_d/boot.log"
exit 0
EOF
    chmod 755 "$_d/sync"
    cat > "$_d/reboot" << EOF
#!/bin/sh
printf '%s\n' "reboot \$*" >> "$_d/boot.log"
exit 0
EOF
    chmod 755 "$_d/reboot"
    : > "$_d/wpa-up"
}

no_reboot() {
    if [ -s "$1/boot.log" ]; then
        echo "$2 rebooted" >&2
        cat "$1/boot.log" >&2
        exit 1
    fi
}

set_printenv() {
    _d=$1
    _ua=$2
    _bc=$3
    cat > "$_d/fw_printenv" << EOF
#!/bin/sh
printf '%s\n' "upgrade_available=${_ua}"
printf '%s\n' "bootcount=${_bc}"
exit 0
EOF
    chmod 755 "$_d/fw_printenv"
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
        PF_UPDATE_FW_PRINTENV="$_d/fw_printenv" \
        PF_UPDATE_REBOOT="$_d/reboot" \
        PF_UPDATE_SYNC="$_d/sync" \
        PF_UPDATE_FLOOR_DIR="$_d/floor" \
        PF_UPDATE_NOTICE_DIR="$_d/floor" \
        PF_UPDATE_UPDATE_DIR="$_d/update" \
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
printf '%s\n' 30 > "$d/floor/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "pf_try=0 wrote the environment" >&2
    exit 1
fi
if [ "$(cat "$d/floor/pending_build")" != 30 ]; then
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
no_reboot "$d" "missing wlan0"

d=$T/notouch
ready_world "$d"
printf '%s\n' other > "$d/input/event0/device/name"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "missing touch committed" >&2
    exit 1
fi
no_reboot "$d" "missing touch"

d=$T/nowpa
ready_world "$d"
rm -f "$d/wpa-up"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "missing wpa_supplicant committed" >&2
    exit 1
fi
no_reboot "$d" "missing wpa"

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
if [ -e "$d/floor/update.floor.tmp" ] || [ -e "$d/floor/rollback_notice" ]; then
    echo "late success left rollback state" >&2
    exit 1
fi

# Success on an already-healthy boot is one fw_setenv -s call and an atomic floor.
d=$T/ok
ready_world "$d"
printf '%s\n' "pf_try=1 pf_slot=a" > "$d/cmdline"
printf '%s\n' 99 > "$d/floor/pending_build"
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
if ! grep -q FLOOR_AT_ENV "$d/fw.log"; then
    echo "floor was not written before the env commit" >&2
    cat "$d/fw.log" >&2
    exit 1
fi
if [ -e "$d/floor/pending_build" ] || [ -e "$d/floor/bad_build" ] || [ -e "$d/floor/rollback_notice" ]; then
    echo "success left pending, bad_build, or a notice" >&2
    exit 1
fi
no_reboot "$d" "healthy commit"

# A non-decimal build does not commit and leaves pending_build in place.
d=$T/badbuild
ready_world "$d"
printf '%s\n' 'PF_BUILD_NUM=01' > "$d/build"
printf '%s\n' "pf_try=1" > "$d/cmdline"
printf '%s\n' 100 > "$d/floor/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ]; then
    echo "non-decimal build committed" >&2
    exit 1
fi
if [ -e "$d/floor/rollback_notice" ] || [ "$(cat "$d/floor/pending_build")" != 100 ]; then
    echo "bad build touched rollback files" >&2
    exit 1
fi

# Both tokens: one fw_setenv covers the commit and rollback=0.
# bad_build is the pending build, which is newer and a different length.
d=$T/both
ready_world "$d"
printf '%s\n' "pf_try=1 pf_rollback=1 pf_slot=a" > "$d/cmdline"
printf '%s\n' 20 > "$d/floor/pending_build"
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
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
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
if [ -e "$d/floor/pending_build" ]; then
    echo "both-tokens left pending_build" >&2
    exit 1
fi

# Rolled-back boot: pf_try=0 pf_rollback=1. Notice, bad_build from pending,
# one fw_setenv that only clears rollback, floor unchanged.
d=$T/rolled
ready_world "$d"
printf '%s\n' 4 > "$d/floor/update.floor"
printf '%s\n' "pf_try=0 pf_rollback=1 pf_slot=a" > "$d/cmdline"
printf '%s\n' 100 > "$d/floor/pending_build"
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
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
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
if [ -e "$d/floor/pending_build" ] || [ -e "$d/floor/update.floor.tmp" ]; then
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
        printf '%s' "$_body" > "$d/floor/pending_build"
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
    if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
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
    if [ -e "$d/floor/pending_build" ]; then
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
printf '%s\n' 100 > "$d/floor/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ] || [ -e "$d/floor/rollback_notice" ] || [ -e "$d/floor/bad_build" ]; then
    echo "unhealthy rollback wrote state" >&2
    exit 1
fi
if [ "$(cat "$d/floor/pending_build")" != 100 ] || [ "$(cat "$d/floor/update.floor")" != 4 ]; then
    echo "unhealthy rollback changed pending or the floor" >&2
    exit 1
fi

# A bad running build on a rolled-back boot writes nothing.
d=$T/roll-badbuild
ready_world "$d"
printf '%s\n' 'PF_BUILD_NUM=01' > "$d/build"
printf '%s\n' "pf_rollback=1" > "$d/cmdline"
printf '%s\n' 100 > "$d/floor/pending_build"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -s "$d/fw.log" ] || [ -e "$d/floor/rollback_notice" ]; then
    echo "bad running build recorded a rollback" >&2
    exit 1
fi
if [ "$(cat "$d/floor/pending_build")" != 100 ]; then
    echo "bad running build removed pending_build" >&2
    exit 1
fi

# A healthy trial removes apply.attempts. It does not reboot.
d=$T/attempts-commit
ready_world "$d"
printf '%s\n' '2 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa' > "$d/update/apply.attempts"
printf '%s\n' "pf_try=1 pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -e "$d/update/apply.attempts" ]; then
    echo "healthy commit left apply.attempts" >&2
    exit 1
fi
no_reboot "$d" "healthy commit attempts"

# A rollback removes apply.attempts and a stale ack.
d=$T/attempts-rollback
ready_world "$d"
printf '%s\n' '2 bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb' > "$d/update/apply.attempts"
printf '%s\n' 7 > "$d/update/rollback_ack"
printf '%s\n' 100 > "$d/floor/pending_build"
printf '%s\n' "pf_rollback=1 pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -e "$d/update/apply.attempts" ] || [ -e "$d/update/rollback_ack" ]; then
    echo "rollback left attempts or ack" >&2
    exit 1
fi
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "rollback attempts path notice" >&2
    exit 1
fi
no_reboot "$d" "rollback attempts"

# Trial give-up reboots once, after sync, while bootcount is under the limit.
d=$T/give-reboot
ready_world "$d"
rm -f "$d/healthy"
set_printenv "$d" 1 1
printf '%s\n' "pf_try=1 pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
printf '%s\n' sync 'reboot -f' > "$d/boot.want"
if ! cmp -s "$d/boot.want" "$d/boot.log"; then
    echo "trial give-up reboot log" >&2
    cat "$d/boot.log" >&2
    exit 1
fi
if [ -s "$d/fw.log" ] || [ -e "$d/floor/update.floor" ]; then
    echo "trial give-up committed" >&2
    exit 1
fi

# bootcount at bootlimit does not reboot. 2 still does.
d=$T/give-limit
ready_world "$d"
rm -f "$d/healthy"
set_printenv "$d" 1 3
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
no_reboot "$d" "bootcount at limit"

d=$T/give-under
ready_world "$d"
rm -f "$d/healthy"
set_printenv "$d" 1 2
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
printf '%s\n' sync 'reboot -f' > "$d/boot.want"
if ! cmp -s "$d/boot.want" "$d/boot.log"; then
    echo "bootcount 2 did not reboot" >&2
    cat "$d/boot.log" >&2
    exit 1
fi

# Unreadable environment does not reboot.
d=$T/give-noread
ready_world "$d"
rm -f "$d/healthy"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
no_reboot "$d" "fw_printenv failure"

d=$T/give-junk
ready_world "$d"
rm -f "$d/healthy"
set_printenv "$d" 1 xyz
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
no_reboot "$d" "unreadable bootcount"

d=$T/give-noua
ready_world "$d"
rm -f "$d/healthy"
set_printenv "$d" 0 1
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
no_reboot "$d" "upgrade_available off"

# Rollback give-up does not reboot even when the trial token is also set.
d=$T/give-rollback
ready_world "$d"
rm -f "$d/healthy"
set_printenv "$d" 1 1
printf '%s\n' "pf_try=1 pf_rollback=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
no_reboot "$d" "rollback give-up"
if [ -e "$d/floor/rollback_notice" ]; then
    echo "unhealthy rollback wrote a notice" >&2
    exit 1
fi

# Old UI paths are symlinks. The script writes only in the floor directory.
d=$T/sym-notice
ready_world "$d"
printf '%s\n' KEEP > "$d/sentinel"
ln -s "$d/sentinel" "$d/update/rollback_notice"
ln -s "$d/sentinel" "$d/update/pending_build"
printf '%s\n' 100 > "$d/floor/pending_build"
printf '%s\n' "pf_rollback=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/sentinel")" != KEEP ]; then
    echo "commit followed a planted symlink" >&2
    exit 1
fi
if [ ! -L "$d/update/rollback_notice" ] || [ ! -L "$d/update/pending_build" ]; then
    echo "commit replaced a planted symlink" >&2
    exit 1
fi
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "notice was not written in the floor directory" >&2
    exit 1
fi
if [ -e "$d/floor/pending_build" ]; then
    echo "symlink case left pending_build" >&2
    exit 1
fi

# issued_at advances only on a healthy trial commit, and only when greater.
d=$T/issued-move
ready_world "$d"
printf '%s\n' 1700000001 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at" 2>/dev/null || true)" != 1700000001 ]; then
    echo "FAIL commit-moves-issued-at" >&2
    exit 1
fi
if [ -e "$d/floor/pending_issued_at" ]; then
    echo "commit left pending_issued_at" >&2
    exit 1
fi

d=$T/issued-equal
ready_world "$d"
printf '%s\n' 100 > "$d/floor/update.issued_at"
printf '%s\n' 100 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at")" != 100 ] || [ -e "$d/floor/pending_issued_at" ]; then
    echo "equal issued_at changed or pending stayed" >&2
    exit 1
fi

d=$T/issued-older
ready_world "$d"
printf '%s\n' 200 > "$d/floor/update.issued_at"
printf '%s\n' 100 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at")" != 200 ]; then
    echo "older issued_at replaced the stored value" >&2
    exit 1
fi

d=$T/issued-len
ready_world "$d"
printf '%s\n' 99 > "$d/floor/update.issued_at"
printf '%s\n' 100 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at")" != 100 ]; then
    echo "length order rejected 100 over 99" >&2
    exit 1
fi

d=$T/issued-len2
ready_world "$d"
printf '%s\n' 999 > "$d/floor/update.issued_at"
printf '%s\n' 1000 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at")" != 1000 ]; then
    echo "length order rejected 1000 over 999" >&2
    exit 1
fi

d=$T/issued-max
ready_world "$d"
printf '%s\n' 9223372036854775806 > "$d/floor/update.issued_at"
printf '%s\n' 9223372036854775807 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at")" != 9223372036854775807 ]; then
    echo "max issued_at was not stored" >&2
    exit 1
fi

d=$T/issued-corrupt
ready_world "$d"
printf '%s\n' abc > "$d/floor/update.issued_at"
printf '%s\n' 50 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/update.issued_at")" != abc ] || [ -e "$d/floor/pending_issued_at" ]; then
    echo "corrupt issued_at was replaced or pending stayed" >&2
    exit 1
fi

d=$T/issued-zero
ready_world "$d"
printf '%s\n' 0 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -e "$d/floor/update.issued_at" ] || [ -e "$d/floor/pending_issued_at" ]; then
    echo "pending 0 wrote issued_at or stayed" >&2
    exit 1
fi

d=$T/issued-rollback
ready_world "$d"
printf '%s\n' 42 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_rollback=1" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -e "$d/floor/update.issued_at" ] || [ -e "$d/floor/pending_issued_at" ]; then
    echo "rollback moved or kept pending_issued_at" >&2
    exit 1
fi

d=$T/issued-nottry
ready_world "$d"
printf '%s\n' 42 > "$d/floor/pending_issued_at"
printf '%s\n' "pf_try=0" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ ! -f "$d/floor/pending_issued_at" ] || [ -e "$d/floor/update.issued_at" ]; then
    echo "pf_try=0 touched issued_at" >&2
    exit 1
fi

# Matching ack on a quiet boot clears notice and ack.
d=$T/ack-match
ready_world "$d"
printf '%s\n' 12 > "$d/floor/rollback_notice"
printf '%s\n' 12 > "$d/update/rollback_ack"
printf '%s\n' "pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -e "$d/floor/rollback_notice" ] || [ -e "$d/update/rollback_ack" ]; then
    echo "FAIL commit-ack-clears-notice" >&2
    exit 1
fi
if [ -s "$d/fw.log" ]; then
    echo "quiet ack boot wrote the environment" >&2
    exit 1
fi

# Mismatching ack is removed; notice stays.
d=$T/ack-miss
ready_world "$d"
printf '%s\n' 12 > "$d/floor/rollback_notice"
printf '%s\n' 7 > "$d/update/rollback_ack"
printf '%s\n' "pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "mismatching ack cleared the notice" >&2
    exit 1
fi
if [ -e "$d/update/rollback_ack" ]; then
    echo "mismatching ack was kept" >&2
    exit 1
fi

# Symlink ack is ignored.
d=$T/ack-sym
ready_world "$d"
printf '%s\n' KEEP > "$d/sentinel"
printf '%s\n' 12 > "$d/floor/rollback_notice"
ln -s "$d/sentinel" "$d/update/rollback_ack"
printf '%s\n' "pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "symlink ack cleared the notice" >&2
    exit 1
fi
if [ ! -L "$d/update/rollback_ack" ] || [ "$(cat "$d/sentinel")" != KEEP ]; then
    echo "symlink ack was followed or replaced" >&2
    exit 1
fi

# FIFO ack is ignored and must not hang.
d=$T/ack-fifo
ready_world "$d"
printf '%s\n' 12 > "$d/floor/rollback_notice"
mkfifo "$d/update/rollback_ack"
printf '%s\n' "pf_slot=a" > "$d/cmdline"
if ! PF_POLL=1 PF_GIVE=0 run_copy "$d" timeout 5; then
    echo "FAIL ack-size-bound FIFO ack hung" >&2
    exit 1
fi
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "FAIL ack-size-bound FIFO ack cleared the notice" >&2
    exit 1
fi
if [ ! -p "$d/update/rollback_ack" ]; then
    echo "FAIL ack-size-bound FIFO ack was removed" >&2
    exit 1
fi
rm -f "$d/update/rollback_ack"

write_padded_ack() {
    python3 - "$1" "$2" "$3" << 'PY'
import sys
path, prefix, n = sys.argv[1], sys.argv[2].encode("ascii"), int(sys.argv[3])
if n < len(prefix):
    raise SystemExit("padded ack is shorter than the prefix")
open(path, "wb").write(prefix + b"\n" * (n - len(prefix)))
PY
}

# 16-byte matching canonical ack is still accepted.
d=$T/ack-16
ready_world "$d"
printf '%s\n' 12 > "$d/floor/rollback_notice"
write_padded_ack "$d/update/rollback_ack" 12 16
printf '%s\n' "pf_slot=a" > "$d/cmdline"
PF_POLL=1 PF_GIVE=0 run_copy "$d"
if [ -e "$d/floor/rollback_notice" ] || [ -e "$d/update/rollback_ack" ]; then
    echo "FAIL ack-size-bound 16-byte canonical ack was refused" >&2
    exit 1
fi

# 17-byte matching-looking ack is stale; notice stays and the ack is not consumed.
d=$T/ack-17
ready_world "$d"
printf '%s\n' 12 > "$d/floor/rollback_notice"
write_padded_ack "$d/update/rollback_ack" 12 17
printf '%s\n' "pf_slot=a" > "$d/cmdline"
if ! PF_POLL=1 PF_GIVE=0 run_copy "$d" timeout 5; then
    echo "FAIL ack-size-bound 17-byte ack hung" >&2
    exit 1
fi
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "FAIL ack-size-bound" >&2
    exit 1
fi
if [ -e "$d/update/rollback_ack" ]; then
    echo "FAIL ack-size-bound 17-byte ack was kept" >&2
    exit 1
fi

# 1 MiB matching-looking ack is stale; notice stays.
d=$T/ack-1m
ready_world "$d"
printf '%s\n' 12 > "$d/floor/rollback_notice"
write_padded_ack "$d/update/rollback_ack" 12 1048576
printf '%s\n' "pf_slot=a" > "$d/cmdline"
if ! PF_POLL=1 PF_GIVE=0 run_copy "$d" timeout 5; then
    echo "FAIL ack-size-bound 1 MiB ack hung" >&2
    exit 1
fi
if [ "$(cat "$d/floor/rollback_notice")" != 12 ]; then
    echo "FAIL ack-size-bound" >&2
    exit 1
fi
if [ -e "$d/update/rollback_ack" ]; then
    echo "FAIL ack-size-bound 1 MiB ack was kept" >&2
    exit 1
fi

echo "update-commit ok"
