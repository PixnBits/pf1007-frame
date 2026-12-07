#!/bin/sh
# make test runs inside a private TMPDIR. When the wrapped command
# returns, every entry still directly under that directory is a leftover:
# this script prints "tmp leftover: <name>" and fails. The private
# directory is always removed afterwards, including on EXIT, INT, TERM,
# and HUP, and including when the wrapped command is killed.
#
# The command is started in the background and waited on. Dash does not
# run a TERM or INT trap while a foreground external command is running,
# so a foreground child would skip this cleanup.
# shellcheck shell=sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
if [ "$#" -lt 1 ]; then
    echo "usage: run_clean_tmp.sh cmd args..." >&2
    exit 2
fi
P=$(mktemp -d "${TMPDIR:-/tmp}/pf-make-test.XXXXXX")
pf_tmp_register "$P"
child=
used_setsid=0
if command -v setsid >/dev/null 2>&1; then
    used_setsid=1
fi
cleanup_child() {
    if [ -n "${child:-}" ]; then
        _c=$child
        child=
        if [ "$used_setsid" -eq 1 ]; then
            pf_own_group_signal TERM "$_c" || true
        fi
        pf_own_pid_signal TERM "$_c" || true
        wait "$_c" 2>/dev/null || true
    fi
}
trap 'cleanup_child; pf_tmp_shutdown; exit 130' INT
trap 'cleanup_child; pf_tmp_shutdown; exit 143' TERM
trap 'cleanup_child; pf_tmp_shutdown; exit 129' HUP
trap 'cleanup_child; pf_tmp_shutdown' EXIT
set +e
if [ "$used_setsid" -eq 1 ]; then
    setsid env TMPDIR="$P" "$@" &
else
    env TMPDIR="$P" "$@" &
fi
child=$!
wait "$child"
rc=$?
child=
set -e
list=$(find "$P" -mindepth 1 -maxdepth 1 | sed 's|.*/||')
if [ -n "$list" ]; then
    printf '%s\n' "$list" | while IFS= read -r name; do
        [ -n "$name" ] || continue
        printf 'tmp leftover: %s\n' "$name"
    done
    if [ "$rc" -eq 0 ]; then
        rc=1
    fi
fi
exit "$rc"
