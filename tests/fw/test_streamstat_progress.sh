#!/bin/sh
# streamstat -p writes bytes=N at most once a second, by temp file and rename.
# A failed progress write does not change the copy or the exit status.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
d=$(mktemp -d)
pf_tmp_register "$d"
trap 'rm -rf "$d"' EXIT
cc -std=c11 -Wall -Wextra -Werror -O2 -o "$d/streamstat" "$ROOT/tools/fw/streamstat.c"
SS=$d/streamstat

fail() {
    printf '%s\n' "test_streamstat_progress: $*" >&2
    exit 1
}

printf 'abc\000def' > "$d/in.bin"
"$SS" -s "$d/st-a" -o "$d/out-a.bin" < "$d/in.bin"
"$SS" -s "$d/st-b" -p "$d/prog-b" -o "$d/out-b.bin" < "$d/in.bin"
cmp "$d/out-a.bin" "$d/out-b.bin"
cmp "$d/st-a" "$d/st-b"
grep -q '^bytes=7$' "$d/prog-b" || fail "final progress bytes"
cmp "$d/in.bin" "$d/out-b.bin"

# Slow input: the progress file shows up within a second and stays monotonic.
rm -f "$d/slow.p"
(
    n=0
    while [ "$n" -lt 8 ]; do
        printf '0123456789abcdef'
        n=$((n + 1))
        sleep 0.3
    done
) | "$SS" -s "$d/slow.stat" -p "$d/slow.p" -o "$d/slow.out" &
sp=$!
seen=0
i=0
prev=0
while [ "$i" -lt 20 ]; do
    if [ -f "$d/slow.p" ]; then
        seen=1
        b=$(awk -F= '$1=="bytes"{print $2}' "$d/slow.p")
        case ${b:-} in
            ''|*[!0-9]*) fail "bad progress value" ;;
        esac
        if [ "$b" -lt "$prev" ]; then
            fail "progress went backwards"
        fi
        if [ "$b" -gt 128 ]; then
            fail "progress above input size"
        fi
        prev=$b
    fi
    i=$((i + 1))
    sleep 0.1
done
wait "$sp"
[ "$seen" -eq 1 ] || fail "progress file did not appear within 1s"
grep -q '^bytes=128$' "$d/slow.p" || fail "final slow progress"
# Hold the current inode. A rename leaves that fd on the old bytes while
# the path shows the new value. An in-place rewrite would not.
exec 7< "$d/slow.p"
printf 'more-bytes-here!!' | "$SS" -s "$d/st-c" -p "$d/slow.p" -o /dev/null
held=$(cat <&7)
exec 7<&-
path=$(cat "$d/slow.p")
[ "$path" != "$held" ] || fail "progress rewrite did not replace the file"
grep -q '^bytes=17$' "$d/slow.p" || fail "progress rewrite did not publish the new size"
[ ! -e "$d/slow.p.tmp" ] || fail "progress temp file was left behind"

set +e
printf 'zzz' | "$SS" -s "$d/st-bad" -p "/proc/no-such-streamstat-dir/p" -o "$d/bad.out"
rc=$?
set -e
[ "$rc" -eq 0 ] || fail "unwritable progress changed the exit status ($rc)"
printf 'zzz' > "$d/zzz"
cmp "$d/zzz" "$d/bad.out"
grep -q '^bytes=3$' "$d/st-bad" || fail "stat file missing after a bad progress path"

echo "test_streamstat_progress ok"
