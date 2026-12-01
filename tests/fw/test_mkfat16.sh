#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
make -C "$ROOT" -s out/host/mkfat16 >/dev/null
MK=$ROOT/out/host/mkfat16
d=$(mktemp -d)
pf_tmp_register "$d"
trap 'rm -rf "$d"' EXIT
"$MK" format "$d/vol.img" $((4 * 1048576))
printf 'hello report\n' > "$d/in.txt"
"$MK" put "$d/vol.img" "$d/in.txt" pf1007-report.txt
# ASan/UBSan on malformed input
cc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -o "$d/mkfat16-asan" "$ROOT/tools/fw/mkfat16.c"
set +e
ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
    UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$d/mkfat16-asan" format "$d/bad.img" 100 >"$d/o" 2>"$d/e"
rc=$?
set -e
if [ "$rc" -eq 0 ]; then
    echo "tiny image was accepted" >&2
    exit 1
fi
if grep -E 'AddressSanitizer|runtime error:' "$d/e"; then
    echo "sanitizer fault" >&2
    cat "$d/e" >&2
    exit 1
fi
echo "test_mkfat16 ok"
