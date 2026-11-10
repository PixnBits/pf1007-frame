#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
make -C "$ROOT" -s out/host/streamstat >/dev/null
SS=$ROOT/out/host/streamstat
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
printf 'abc\000def' > "$d/in.bin"
"$SS" -s "$d/st" -o "$d/out.bin" < "$d/in.bin"
cmp "$d/in.bin" "$d/out.bin"
grep -q '^bytes=7$' "$d/st"
grep -q '^nonzero=6$' "$d/st"
want=$(sha256sum "$d/in.bin" | awk '{ print $1 }')
got=$(awk -F= '$1=="sha256"{print $2}' "$d/st")
[ "$want" = "$got" ]
cc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -o "$d/ss-asan" "$ROOT/tools/fw/streamstat.c"
printf 'x' | ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
    "$d/ss-asan" -s "$d/st2" -o /dev/null
# -o - opens a file named "-". It does not mean stdout.
rm -f "$d/-"
_dash=$(cd "$d" && "$SS" -s "$d/st3" -o - < "$d/in.bin")
[ -z "$_dash" ]
[ -f "$d/-" ]
cmp "$d/in.bin" "$d/-"
rm -f "$d/-"
"$SS" -s "$d/st4" < "$d/in.bin" > "$d/stdout.bin"
cmp "$d/in.bin" "$d/stdout.bin"
echo "test_streamstat ok"
