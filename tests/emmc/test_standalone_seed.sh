#!/bin/sh
# Fresh /data must not be seeded with setup_done=1. SD images still are.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
PROP=$ROOT/tools/frame/pf-standalone.proposed.sh
MK=$ROOT/image/mk-sd-image.sh

fail() {
    printf '%s\n' "test_standalone_seed: $*" >&2
    exit 1
}

[ -f "$PROP" ] || fail "missing $PROP"

if awk '
    function code(s) {
        sub(/^[ \t]+/, "", s)
        return s !~ /^#/
    }
    {
        if (!code($0)) {
            next
        }
        if (index($0, "setup_done") > 0) {
            found = 1
        }
    }
    END { exit found ? 0 : 1 }
' "$PROP"; then
    fail "pf-standalone.proposed.sh still writes setup_done"
fi

want='[ -e /data/config/photo_dir ] || echo /data/photos > /data/config/photo_dir'
got=$(awk '
    function code(s) {
        sub(/^[ \t]+/, "", s)
        return s !~ /^#/
    }
    {
        if (!code($0)) {
            next
        }
        if (index($0, "photo_dir") > 0) {
            sub(/^[ \t]+/, "", $0)
            print
            exit
        }
    }
' "$PROP")
if [ "$got" != "$want" ]; then
    fail "photo_dir seed line changed: $got"
fi

if ! grep -F -q "printf 'setup_done=1\\n' > \"\$p2/config/prefs.txt\"" "$MK"; then
    fail "mk-sd-image.sh no longer seeds setup_done=1"
fi

run=$(printf '%s\n' "$want" | sed \
    -e 's#\[ -e /data/config/photo_dir \]#[ -e "$SEED/config/photo_dir" ]#' \
    -e 's#> /data/config/photo_dir#> "$SEED/config/photo_dir"#')
if [ "$run" = "$want" ]; then
    fail "could not retarget the seed line"
fi

T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
SEED=$T/data
mkdir -p "$SEED/config"
eval "$run"
printf '/data/photos\n' | cmp - "$SEED/config/photo_dir" || fail "photo_dir contents"
if [ -e "$SEED/config/prefs.txt" ]; then
    fail "prefs.txt was created"
fi

printf 'keep\n' > "$SEED/config/photo_dir"
eval "$run"
printf 'keep\n' | cmp - "$SEED/config/photo_dir" || fail "photo_dir overwritten"
if [ -e "$SEED/config/prefs.txt" ]; then
    fail "prefs.txt was created on the second seed"
fi

echo "test_standalone_seed ok"
