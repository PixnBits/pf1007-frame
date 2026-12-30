#!/bin/sh
# One offline command to sign a PF1007 release on a YubiKey.
# Python prompts for the PIN and keeps it inside that process.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
unset PF_SIGN_PIN
work=$(mktemp -d "${TMPDIR:-/tmp}/pf1007-yk-sign.XXXXXX")
if [ -n "${PF_SIGN_YUBIKEY_TRACE:-}" ]; then
    printf '%s\n' "$work" > "$PF_SIGN_YUBIKEY_TRACE"
fi
child=

# shellcheck disable=SC2317  # registered as EXIT/INT/TERM handlers
stop_child() {
    if [ -n "${child:-}" ]; then
        kill -TERM "$child" 2>/dev/null || true
        wait "$child" 2>/dev/null || true
        child=
    fi
}

# shellcheck disable=SC2317  # registered as EXIT/INT/TERM handlers
on_exit() {
    status=$?
    trap - EXIT INT TERM
    stop_child
    rm -rf "$work"
    exit "$status"
}

# shellcheck disable=SC2317  # registered as INT/TERM handlers
on_signal() {
    trap - EXIT INT TERM
    stop_child
    rm -rf "$work"
    exit 1
}

trap on_exit EXIT
trap on_signal INT
trap on_signal TERM

export PF_SIGN_YUBIKEY_WORK="$work"
python3 -I -u "$ROOT/tools/release/sign_yubikey.py" "$@" &
child=$!
set +e
wait "$child"
status=$?
set -e
child=
exit "$status"
