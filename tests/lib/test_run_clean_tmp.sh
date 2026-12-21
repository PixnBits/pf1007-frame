#!/bin/sh
# Proves tests/lib/run_clean_tmp.sh: clean pass, leftover file, leftover
# dotfile, preserved failure status, signal cleanup, and a child TMPDIR
# nested under the caller's TMPDIR. This script leaves nothing behind.
# shellcheck shell=sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
WRAP=$ROOT/tests/lib/run_clean_tmp.sh
PARENT=$(mktemp -d "${TMPDIR:-/tmp}/pf-run-clean.XXXXXX")
trap 'rm -rf "$PARENT"' EXIT INT TERM HUP
SH=/bin/sh

fail() {
    printf '%s\n' "test_run_clean_tmp: $*" >&2
    if [ -f "$PARENT/out" ]; then
        printf '%s\n' '--- out ---' >&2
        cat "$PARENT/out" >&2 || true
    fi
    if [ -f "$PARENT/err" ]; then
        printf '%s\n' '--- err ---' >&2
        cat "$PARENT/err" >&2 || true
    fi
    exit 1
}

empty_dir() {
    _left=$(find "$1" -mindepth 1 -maxdepth 1 -print)
    [ -z "$_left" ] || fail "$2 not empty: $_left"
}

runw() {
    _dir=$1
    shift
    set +e
    TMPDIR=$_dir "$SH" "$WRAP" "$@" >"$PARENT/out" 2>"$PARENT/err"
    wrc=$?
    set -e
}

# (a) clean command passes and the private directory is gone.
# (f) the child sees TMPDIR under the caller's TMPDIR.
D=$PARENT/a
mkdir "$D"
rm -f "$PARENT/seen"
runw "$D" "$SH" -c 'printf %s "$TMPDIR" > "$1"' sh "$PARENT/seen"
[ "$wrc" -eq 0 ] || fail "clean rc $wrc"
[ -s "$PARENT/seen" ] || fail "child did not record TMPDIR"
seen=$(cat "$PARENT/seen")
case "$seen" in
    "$D"/*) ;;
    *) fail "child TMPDIR $seen is not under caller $D" ;;
esac
[ "$seen" != "$D" ] || fail "child TMPDIR is the caller TMPDIR"
[ ! -e "$seen" ] || fail "private dir still exists: $seen"
if grep -q 'tmp leftover:' "$PARENT/out"; then
    fail "clean command reported a leftover"
fi
empty_dir "$D" "clean caller dir"

# (b) a leftover file fails and names the entry.
D=$PARENT/b
mkdir "$D"
runw "$D" "$SH" -c 'touch "$TMPDIR/leftover"'
[ "$wrc" -ne 0 ] || fail "file leftover rc 0"
grep -F -x 'tmp leftover: leftover' "$PARENT/out" >/dev/null || fail "file leftover not named"
empty_dir "$D" "file leftover caller dir"

# (c) a leftover dotfile fails and names the entry.
D=$PARENT/c
mkdir "$D"
runw "$D" "$SH" -c 'touch "$TMPDIR/.hidden"'
[ "$wrc" -ne 0 ] || fail "dotfile leftover rc 0"
grep -F -x 'tmp leftover: .hidden' "$PARENT/out" >/dev/null || fail "dotfile leftover not named"
empty_dir "$D" "dotfile leftover caller dir"

# (d) a failing command keeps its status, with and without a leftover.
D=$PARENT/d
mkdir "$D"
runw "$D" "$SH" -c 'touch "$TMPDIR/x"; exit 4'
[ "$wrc" -eq 4 ] || fail "fail-with-leftover rc $wrc"
grep -F -x 'tmp leftover: x' "$PARENT/out" >/dev/null || fail "fail-with-leftover not named"
empty_dir "$D" "fail-with-leftover caller dir"
runw "$D" "$SH" -c 'exit 3'
[ "$wrc" -eq 3 ] || fail "clean failure rc $wrc"
if grep -q 'tmp leftover:' "$PARENT/out"; then
    fail "clean failure reported a leftover"
fi
empty_dir "$D" "clean failure caller dir"

# (e) TERM and INT to the wrapper remove the private directory.
if ! command -v python3 >/dev/null 2>&1; then
    fail "python3 is required to reset signals for the wrapper"
fi
signal_case() {
    _sig=$1
    _name=$2
    D=$PARENT/sig-$_name
    mkdir "$D"
    rm -f "$PARENT/seen" "$PARENT/out" "$PARENT/err"
    set +e
    TMPDIR=$D setsid python3 -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
signal.signal(signal.SIGTERM, signal.SIG_DFL)
os.execv(sys.argv[1], sys.argv[1:])' \
        "$SH" "$WRAP" "$SH" -c 'printf %s "$TMPDIR" > "$1"; sleep 30' sh "$PARENT/seen" \
        >"$PARENT/out" 2>"$PARENT/err" &
    wpid=$!
    set -e
    _i=0
    while [ ! -s "$PARENT/seen" ] && [ "$_i" -lt 50 ]; do
        sleep 0.1
        _i=$((_i + 1))
    done
    [ -s "$PARENT/seen" ] || fail "$_name did not record TMPDIR"
    seen=$(cat "$PARENT/seen")
    kill -"$_sig" "$wpid" 2>/dev/null || true
    _i=0
    while kill -0 "$wpid" 2>/dev/null && [ "$_i" -lt 50 ]; do
        sleep 0.1
        _i=$((_i + 1))
    done
    if kill -0 "$wpid" 2>/dev/null; then
        kill -KILL "$wpid" 2>/dev/null || true
        wait "$wpid" 2>/dev/null || true
        fail "$_name wrapper survived"
    fi
    wait "$wpid" 2>/dev/null || true
    [ ! -e "$seen" ] || fail "$_name private dir still exists: $seen"
    empty_dir "$D" "$_name caller dir"
}
signal_case TERM term
signal_case INT int

echo "test_run_clean_tmp ok"
