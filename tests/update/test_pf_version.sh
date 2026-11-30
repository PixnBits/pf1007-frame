#!/bin/sh
# PF_VERSION stamp and the release sign check. Does not open a key.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
SIGN=$ROOT/tools/release/sign.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/pfver.XXXXXX")
pf_tmp_register "$T"
cleanup() { rm -rf "$T"; }
trap cleanup EXIT

fail() { echo "pf_version: $*" >&2; exit 1; }

# Sourcing with the stamp unset yields 1.0.0.
ver=$(ROOT="$ROOT" sh -c '. "$ROOT/image/common.sh"; printf "%s" "$PF_VERSION"')
[ "$ver" = "1.0.0" ] || fail "default PF_VERSION is $ver"

for bad in 1 01.2 1. 1.0.0x 10.10.10.10x abc 1.2.3.4.5; do
    if ROOT="$ROOT" PF_VERSION="$bad" sh -c '. "$ROOT/image/common.sh"' >/dev/null 2>"$T/err"; then
        fail "accepted $bad"
    fi
    grep -q "dotted version" "$T/err" || fail "no message for $bad"
done
ROOT="$ROOT" PF_VERSION=10.10.10.10 sh -c '. "$ROOT/image/common.sh"; [ "$PF_VERSION" = 10.10.10.10 ]' \
    || fail "four components refused"

# Mismatch exits before the key is opened and writes no output directory.
mkdir -p "$T/z"
: > "$T/z/z" 
: > "$T/z/d"
: > "$T/z/i"
set +e
PF_SIGN_RELEASE=1 PF_VERSION= "$SIGN" --key "$T/no-key" --version 9.9.9 --build 1 --min-from 0 \
    --issued-at 1700000000 \
    --zimage "$T/z/z" --dtb "$T/z/d" --initrd "$T/z/i" --out "$T/out-bad" >"$T/bad.out" 2>"$T/bad.err"
rc=$?
set -e
[ "$rc" -eq 1 ] || fail "mismatch rc $rc"
grep -q "PF_VERSION does not match" "$T/bad.err" || fail "mismatch text"
grep -q "key is not a regular file" "$T/bad.err" && fail "key opened on mismatch"
[ ! -e "$T/out-bad" ] || fail "mismatch wrote output"

set +e
env -u PF_VERSION PF_SIGN_RELEASE=1 "$SIGN" --key "$T/no-key" --version 1.0.0 --build 1 --min-from 0 \
    --issued-at 1700000000 \
    --zimage "$T/z/z" --dtb "$T/z/d" --initrd "$T/z/i" --out "$T/out-ok" >"$T/ok.out" 2>"$T/ok.err"
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "matching version should still fail closed without a key"
grep -q "key is not a regular file" "$T/ok.err" || fail "version check did not reach the key: $(cat "$T/ok.err")"
grep -q "PF_VERSION does not match" "$T/ok.err" && fail "stamp rejected 1.0.0"
[ ! -e "$T/out-ok" ] || fail "key failure wrote output"

# Unset PF_SIGN_RELEASE still accepts a non-stamp version far enough to see the key.
set +e
env -u PF_VERSION "$SIGN" --key "$T/no-key" --version 1.2.3 --build 1 --min-from 0 \
    --issued-at 1700000000 \
    --zimage "$T/z/z" --dtb "$T/z/d" --initrd "$T/z/i" --out "$T/out-old" >"$T/old.out" 2>"$T/old.err"
rc=$?
set -e
grep -q "key is not a regular file" "$T/old.err" || fail "non-release sign blocked: $(cat "$T/old.err")"
[ "$rc" -ne 0 ] || fail "missing key should fail"

echo "test_pf_version ok"
