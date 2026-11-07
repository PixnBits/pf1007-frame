#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf '%s\n' \
    'mac 00:11:22:33:44:55 ok' \
    'cid abcdef0123456789abcdef0123456789' \
    'cid=abc123' \
    'manfid=0x15' \
    'ro.serialno=secretserial' \
    'psk=supersecret' \
    'password=hunter2' \
    'token=abc' \
    'UDISK/photo.jpg' \
    > "$work/in.txt"
pf_sanitize_file "$work/in.txt" "$work/out.txt"
if grep -E '00:11:22:33:44:55|abcdef0123456789abcdef0123456789|abc123|0x15|supersecret|hunter2|secretserial' \
    "$work/out.txt"; then
    echo "sanitizer left a secret" >&2
    cat "$work/out.txt" >&2
    exit 1
fi
grep -q '\[mac\]' "$work/out.txt"
grep -q '\[id\]' "$work/out.txt"
grep -q '\[secret\]' "$work/out.txt"
grep -q '\[media\]' "$work/out.txt"
echo "test_sanitize ok"
