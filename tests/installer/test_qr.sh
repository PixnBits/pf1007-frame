#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
d=$(mktemp -d)
pf_tmp_register "$d"
trap 'rm -rf "$d"' EXIT
cc -std=c11 -Wall -Wextra -Werror -O2 -I"$ROOT/src/installer" \
    -o "$d/qr" "$ROOT/tests/installer/test_qr.c" "$ROOT/src/installer/qr.c"
"$d/qr"
cc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -I"$ROOT/src/installer" -o "$d/qr-asan" \
    "$ROOT/tests/installer/test_qr.c" "$ROOT/src/installer/qr.c"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$d/qr-asan"
echo "test_qr ok"
