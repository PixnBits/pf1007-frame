#!/bin/sh
# A SOURCE_DATE_EPOCH change must relink pf1007-timeset when sources stay put.
# The same epoch must not relink. Clean and umask 002 links must match.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

T=$(mktemp -d "${TMPDIR:-/tmp}/sde-relink.XXXXXX")
pf_tmp_register "$T"

# Ship lists name files. The epoch stamp must not be one of them.
for ship in tools/frame/install.manifest tools/frame/install-timeset.sh \
    image/initramfs/list.txt.in image/initramfs/gen.sh image/pack-boot.sh; do
    if grep -F '.source-date-epoch' "$ship" >/dev/null 2>&1; then
        fail "stamp name is in $ship"
    fi
done

mkdir -p "$T/src/net" "$T/third_party/lvgl/src" "$T/docker"
cp "$ROOT/Makefile" "$T/Makefile"
cp "$ROOT/src/net/timeset_main.c" "$ROOT/src/net/timepol.c" \
    "$ROOT/src/net/timepol.h" "$ROOT/src/net/clock.c" "$ROOT/src/net/clock.h" \
    "$T/src/net/"
cp "$ROOT/docker/frame.Dockerfile" "$ROOT/docker/sim.Dockerfile" \
    "$ROOT/docker/image.Dockerfile" "$ROOT/docker/snapshot.sources" \
    "$T/docker/"

BIN=$T/out/bin/pf1007-timeset
STAMP=$T/out/.source-date-epoch
FLOOR=$T/absent-floor
HORIZON=$((20 * 365 * 24 * 3600))
EPOCH_A=1700000000
EPOCH_B=1700001000

build_timeset() {
    _epoch=$1
    _log=$2
    make -C "$T" --no-print-directory \
        SOURCE_DATE_EPOCH="$_epoch" out/bin/pf1007-timeset >"$_log" 2>&1
}

bin_hash() {
    sha256sum "$BIN" | awk '{print $1}'
}

dry_rc() {
    if "$BIN" dry-step "$1" "$FLOOR"; then
        printf '0\n'
    else
        printf '%s\n' "$?"
    fi
}

expect_rc() {
    _want=$1
    _when=$2
    _got=$(dry_rc "$_when")
    if [ "$_got" != "$_want" ]; then
        fail "dry-step $_when: got $_got want $_want"
    fi
}

linked() {
    grep -q 'timeset_main.c' "$1"
}

show_log() {
    printf '%s\n' "--- $1 ---" >&2
    cat "$1" >&2
}

umask 022
build_timeset "$EPOCH_A" "$T/make-a.log" || {
    show_log "$T/make-a.log"
    fail "epoch A build failed"
}
linked "$T/make-a.log" || {
    show_log "$T/make-a.log"
    fail "epoch A did not link pf1007-timeset"
}
expect_rc 0 $((EPOCH_A + HORIZON))
expect_rc 1 $((EPOCH_A + HORIZON + 1))
hash_a=$(bin_hash)

build_timeset "$EPOCH_A" "$T/make-a2.log" || {
    show_log "$T/make-a2.log"
    fail "unchanged epoch rebuild failed"
}
if linked "$T/make-a2.log"; then
    show_log "$T/make-a2.log"
    fail "unchanged SOURCE_DATE_EPOCH relinked pf1007-timeset"
fi
hash_a2=$(bin_hash)
if [ "$hash_a2" != "$hash_a" ]; then
    fail "unchanged epoch changed the timeset hash"
fi

build_timeset "$EPOCH_B" "$T/make-b.log" || {
    show_log "$T/make-b.log"
    fail "epoch B build failed"
}
if ! linked "$T/make-b.log"; then
    show_log "$T/make-b.log"
    fail "epoch change did not relink out/bin/pf1007-timeset"
fi
hash_b=$(bin_hash)
if [ "$hash_b" = "$hash_a" ]; then
    fail "relink after epoch change left the timeset bytes unchanged"
fi
expect_rc 0 $((EPOCH_B + HORIZON))
expect_rc 1 $((EPOCH_B + HORIZON + 1))
expect_rc 0 $((EPOCH_A + HORIZON))

if [ ! -f "$STAMP" ]; then
    fail "missing $STAMP"
fi
printf '%s\n' "$EPOCH_B" | cmp -s - "$STAMP" || fail "stamp is not epoch B"
stamp_mode=$(stat -c '%a' "$STAMP")
if [ "$stamp_mode" != "644" ]; then
    fail "stamp mode is $stamp_mode"
fi
if [ -e "$STAMP.tmp" ]; then
    fail "stamp temp file was left behind"
fi
stamp_mtime=$(stat -c '%Y' "$STAMP")
found=$(find "$T/out" -name '.source-date-epoch' -print)
if [ "$found" != "$STAMP" ]; then
    fail "stamp leaked under out/: $found"
fi

build_timeset "$EPOCH_B" "$T/make-b2.log" || {
    show_log "$T/make-b2.log"
    fail "second epoch B build failed"
}
if linked "$T/make-b2.log"; then
    show_log "$T/make-b2.log"
    fail "same epoch relinked pf1007-timeset"
fi
hash_b2=$(bin_hash)
if [ "$hash_b2" != "$hash_b" ]; then
    fail "incremental epoch B changed the timeset hash"
fi
stamp_mtime2=$(stat -c '%Y' "$STAMP")
if [ "$stamp_mtime2" != "$stamp_mtime" ]; then
    fail "unchanged epoch rewrote the stamp"
fi

rm -f "$BIN"
build_timeset "$EPOCH_B" "$T/make-clean.log" || {
    show_log "$T/make-clean.log"
    fail "clean epoch B rebuild failed"
}
linked "$T/make-clean.log" || {
    show_log "$T/make-clean.log"
    fail "clean rebuild did not link pf1007-timeset"
}
hash_clean=$(bin_hash)
if [ "$hash_clean" != "$hash_b" ]; then
    fail "clean rebuild hash $hash_clean != incremental $hash_b"
fi

rm -f "$BIN"
umask 002
build_timeset "$EPOCH_B" "$T/make-002.log" || {
    show_log "$T/make-002.log"
    fail "umask 002 rebuild failed"
}
umask 022
hash_002=$(bin_hash)
if [ "$hash_002" != "$hash_b" ]; then
    fail "umask 002 hash $hash_002 != umask 022 hash $hash_b"
fi
stamp_mode=$(stat -c '%a' "$STAMP")
if [ "$stamp_mode" != "644" ]; then
    fail "umask 002 left stamp mode $stamp_mode"
fi

printf '%s\n' "sde-relink ok"
