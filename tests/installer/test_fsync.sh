#!/bin/sh
# Per-file durability is fsync(2). busybox `sync -f FILE` is syncfs(2).
# GNU /usr/bin/sync FILE is sync(2). The helper must not use either.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/trace.sh"

work=$(mktemp -d)
pf_tmp_register "$work"
trap 'rm -rf "$work"' EXIT

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

command -v busybox >/dev/null || fail "busybox missing"
command -v strace >/dev/null || fail "strace missing"

body=$(awk '/^pf_fsync_file\(\)/,/^}/' "$ROOT/image/installer/lib/trace.sh")
if printf '%s\n' "$body" | grep -q 'sync -f'; then
    fail "helper passes sync -f"
fi
if printf '%s\n' "$body" | grep -q '/usr/bin/sync'; then
    fail "helper calls GNU sync"
fi

f=$work/a
printf x > "$f"

strace -o "$work/s1" -e trace=fsync,fdatasync,sync,syncfs busybox sync "$f"
grep -q 'fsync(' "$work/s1" || fail "busybox sync FILE was not fsync"
if grep -q 'syncfs(' "$work/s1"; then
    fail "busybox sync FILE called syncfs"
fi

strace -o "$work/s2" -e trace=fsync,fdatasync,sync,syncfs busybox sync -f "$f"
grep -q 'syncfs(' "$work/s2" || fail "busybox sync -f was not syncfs"

strace -f -o "$work/s3" -e trace=fsync,fdatasync,sync,syncfs \
    sh -c '. "$1"; pf_fsync_file "$2"' sh "$ROOT/image/installer/lib/trace.sh" "$f"
grep -q 'fsync(' "$work/s3" || fail "pf_fsync_file was not fsync"
if grep -q 'syncfs(' "$work/s3"; then
    fail "pf_fsync_file called syncfs"
fi

echo "test_fsync ok"
