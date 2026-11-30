#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/sanitize.sh"
work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT
printf '%s\n' \
    'mac 00:11:22:33:44:55 ok' \
    'mac 00.11.22.33.44.55 ok' \
    'cid abcdef0123456789abcdef0123456789' \
    'cid=abc123' \
    'CID: deadbeef' \
    'manfid=0x15' \
    'ro.serialno=secretserial' \
    'Serial: ABCDEFGH' \
    'psk=supersecret' \
    'PSK: super-psk' \
    'password=hunter2' \
    'Password = "HunterMix"' \
    'token=abc' \
    'token: abc-token' \
    'ssid=MyWifiName' \
    'address=10.1.2.3' \
    'src fe80::abcd end' \
    'UDISK/photo.jpg' \
    > "$work/in.txt"
pf_sanitize_file "$work/in.txt" "$work/out.txt"
if grep -E '00:11:22:33:44:55|00\.11\.22\.33\.44\.55|abcdef0123456789abcdef0123456789|abc123|deadbeef|0x15|supersecret|super-psk|hunter2|HunterMix|secretserial|ABCDEFGH|abc-token|MyWifiName|10\.1\.2\.3|fe80::abcd' \
    "$work/out.txt"; then
    echo "sanitizer left a secret" >&2
    cat "$work/out.txt" >&2
    exit 1
fi
grep -q '\[mac\]' "$work/out.txt"
grep -q '\[id\]' "$work/out.txt"
grep -q '\[secret\]' "$work/out.txt"
grep -q '\[media\]' "$work/out.txt"
grep -q '\[addr\]' "$work/out.txt"
echo "test_sanitize ok"
! (pf_sanitize_line 'SSID="SYNTHETIC MULTIWORD SECRET" password="SYNTHETIC MULTIWORD PASSWORD"' | grep -q MULTIWORD)
