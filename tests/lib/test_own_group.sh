#!/bin/sh
# The group-signal guard refuses 1, 0, empty, non-numeric, and $$.
# Those calls must not invoke kill. A later case signals only a setsid
# child of this shell.
# shellcheck shell=sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/check.sh"

fail() {
    printf '%s\n' "test_own_group: $*" >&2
    exit 1
}

T=
child=
cleanup() {
    if [ -n "${child:-}" ]; then
        _c=$child
        child=
        case $_c in
            ''|*[!0-9]*|0*|1) ;;
            *)
                if [ "$_c" != "$$" ] && [ -r "/proc/$_c/status" ]; then
                    _pp=$(awk '/^PPid:/ { print $2; exit }' "/proc/$_c/status")
                    if [ "$_pp" = "$$" ]; then
                        command kill -TERM "$_c" 2>/dev/null || true
                        wait "$_c" 2>/dev/null || true
                    fi
                fi
                ;;
        esac
    fi
    if [ -n "${T:-}" ]; then
        rm -rf "$T"
    fi
    pf_tmp_shutdown
}
trap cleanup EXIT INT TERM HUP
T=$(mktemp -d "${TMPDIR:-/tmp}/own-group.XXXXXX")
pf_tmp_register "$T"

log=$T/kill.log
: > "$log"
kill() {
    printf '%s\n' "$*" >> "$log"
    return 0
}

refuse_id() {
    _id=$1
    pf_own_group_ok "$_id" && fail "group_ok accepted [$1]"
    pf_own_pid_ok "$_id" && fail "pid_ok accepted [$1]"
    pf_check_group_ok "$_id" && fail "check group_ok accepted [$1]"
    pf_own_group_signal KILL "$_id" || true
    pf_own_pid_signal KILL "$_id" || true
    pf_own_group_alive "$_id" || true
    pf_check_group_signal KILL "$_id" || true
    pf_check_pid_signal KILL "$_id" || true
}

refuse_id 1
refuse_id 0
refuse_id ''
refuse_id abc
refuse_id '$$'
refuse_id "$$"
refuse_id --
refuse_id -1
refuse_id 01
refuse_id 00
pf_own_group_signal KILL -1 || true
pf_check_group_signal TERM -1 || true
pf_check_pid_signal KILL 1 || true

mkdir -p "$T/work"
export PF_WORK="$T/work"
for _bad in 1 0 '' abc '$$' -1 01; do
    printf '%s\n' "$_bad" > "$PF_WORK/chk.pgid"
    pf_check_stop || fail "check_stop failed on [$_bad]"
done
printf '%s\n' '$$' > "$PF_WORK/chk.pgid"
# The file contains the two characters, not this shell's pid.
pf_check_stop || fail "check_stop failed on dollar-dollar"
printf '%s\n' "$$" > "$PF_WORK/chk.pgid"
pf_check_stop || fail "check_stop failed on self"

if [ -s "$log" ]; then
    fail "kill ran for a refused id: $(cat "$log")"
fi
printf '%s\n' "ok refuse bad ids"

unset -f kill

command -v setsid >/dev/null || fail "setsid is required"
setsid sleep 60 >/dev/null 2>&1 &
child=$!
_i=0
while [ "$_i" -lt 50 ]; do
    if [ -r "/proc/$child/stat" ]; then
        break
    fi
    sleep 0.05
    _i=$((_i + 1))
done
[ -r "/proc/$child/stat" ] || fail "setsid child did not appear"
_pp=$(awk '/^PPid:/ { print $2; exit }' "/proc/$child/status")
[ "$_pp" = "$$" ] || fail "setsid child ppid $_pp is not $$"
pf_own_group_ok "$child" || fail "group_ok rejected own setsid child $child"
pf_own_pid_ok "$child" || fail "pid_ok rejected own setsid child $child"
pf_check_group_ok "$child" || fail "check group_ok rejected own setsid child $child"

# Stub again: the success path must name this child, and must not use -1.
: > "$log"
kill() {
    printf '%s\n' "$*" >> "$log"
    return 0
}
pf_own_group_signal TERM "$child" || fail "group_signal refused own child"
pf_check_group_signal KILL "$child" || fail "check group_signal refused own child"
pf_check_pid_signal TERM "$child" || fail "check pid_signal refused own child"
grep -F -x -- "-TERM -$child" "$log" >/dev/null || fail "missing group term: $(cat "$log")"
grep -F -x -- "-KILL -$child" "$log" >/dev/null || fail "missing group kill: $(cat "$log")"
grep -F -x -- "-TERM $child" "$log" >/dev/null || fail "missing positive term: $(cat "$log")"
if grep -E '(^| )-1($| )' "$log" >/dev/null; then
    fail "log contains -1: $(cat "$log")"
fi
# The child is still alive: the stub swallowed the signal.
command kill -0 "$child" 2>/dev/null || fail "stubbed signal delivered to the child"
unset -f kill

pf_own_group_signal TERM "$child" || fail "real group_signal failed"
_i=0
while command kill -0 "$child" 2>/dev/null && [ "$_i" -lt 50 ]; do
    sleep 0.05
    _i=$((_i + 1))
done
if command kill -0 "$child" 2>/dev/null; then
    fail "own setsid child survived group term"
fi
wait "$child" 2>/dev/null || true
child=

# A plain background child is ours, and it is not a group leader.
sleep 60 >/dev/null 2>&1 &
child=$!
_pp=$(awk '/^PPid:/ { print $2; exit }' "/proc/$child/status")
[ "$_pp" = "$$" ] || fail "plain child ppid $_pp"
if pf_own_group_ok "$child"; then
    fail "plain child accepted as a group leader"
fi
pf_own_pid_ok "$child" || fail "plain child rejected"
: > "$log"
kill() {
    printf '%s\n' "$*" >> "$log"
    return 0
}
pf_own_group_signal KILL "$child" || true
if [ -s "$log" ]; then
    fail "group_signal killed a non-leader: $(cat "$log")"
fi
unset -f kill
pf_own_pid_signal TERM "$child" || fail "real pid_signal failed"
_i=0
while command kill -0 "$child" 2>/dev/null && [ "$_i" -lt 50 ]; do
    sleep 0.05
    _i=$((_i + 1))
done
if command kill -0 "$child" 2>/dev/null; then
    fail "plain child survived positive term"
fi
wait "$child" 2>/dev/null || true
child=

printf '%s\n' "test_own_group ok"
