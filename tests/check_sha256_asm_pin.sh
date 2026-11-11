#!/bin/sh
# Vendored sha256-armv4.pl must match third_party/LOCK.
# When the linux tarball is already cached, also match image/sources.lock
# and the archived member. No network.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"

LOCK=$ROOT/third_party/LOCK
PL=$ROOT/third_party/sha256-armv4/sha256-armv4.pl
member_sha=$(awk '$0 == "third_party/sha256-armv4/sha256-armv4.pl" {
    getline
    if ($1 == "sha256") { print $2; exit }
}' "$LOCK")
member=$(awk '$1 == "member" { print $2; exit }' "$LOCK")
tarball_sha=$(awk '$1 == "tarball_sha256" { print $2; exit }' "$LOCK")
lock_linux=$(awk '$1 == "linux" { print $3; exit }' "$ROOT/image/sources.lock")

if [ -z "$member_sha" ] || [ -z "$member" ] || [ -z "$tarball_sha" ] || [ -z "$lock_linux" ]; then
    echo "sha256-armv4 pin lines missing" >&2
    exit 1
fi
if [ "$tarball_sha" != "$lock_linux" ]; then
    echo "LOCK tarball sha != image/sources.lock linux" >&2
    echo "lock  $tarball_sha" >&2
    echo "sources $lock_linux" >&2
    exit 1
fi
got=$(sha256sum "$PL" | awk '{ print $1 }')
if [ "$got" != "$member_sha" ]; then
    echo "vendored sha256-armv4.pl sha mismatch" >&2
    echo "got  $got" >&2
    echo "want $member_sha" >&2
    exit 1
fi

tarball=""
if [ -n "${PF_SRC_CACHE:-}" ] && [ -f "$PF_SRC_CACHE/linux" ]; then
    tarball=$PF_SRC_CACHE/linux
elif [ -f "$ROOT/out/src-cache/linux" ]; then
    tarball=$ROOT/out/src-cache/linux
fi
if [ -z "$tarball" ]; then
    echo "tarball not cached: member pin only"
    exit 0
fi

got_tar=$(sha256sum "$tarball" | awk '{ print $1 }')
if [ "$got_tar" != "$lock_linux" ]; then
    echo "cached linux tarball sha mismatch" >&2
    echo "got  $got_tar" >&2
    echo "want $lock_linux" >&2
    exit 1
fi
if ! tar -xOf "$tarball" "$member" | cmp - "$PL" >/dev/null; then
    echo "tarball member != vendored $PL" >&2
    exit 1
fi
echo "check_sha256_asm_pin ok"
