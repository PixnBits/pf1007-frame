#!/bin/sh
# Host fwtool checks. Fixtures are generated under TMPDIR. No firmware is committed.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
make -C "$ROOT" out/host/fwtool >/dev/null
FW=$ROOT/out/host/fwtool
fix=$(mktemp -d)
trap 'rm -rf "$fix"' EXIT
python3 "$ROOT/tests/fw/make_fixture_emmc.py" "$fix" >/dev/null

"$FW" mbr "$fix/emmc-user.img" > "$fix/mbr-got.txt"
cmp "$fix/mbr-got.txt" "$fix/mbr-expect.txt"
set -- $(awk '$1 == "p7" { print $2, $3 }' "$fix/mbr-got.txt")
dd if="$fix/emmc-user.img" of="$fix/p7.img" bs=512 skip="$1" count="$2" status=none
label=$(dumpe2fs -h "$fix/p7.img" 2>/dev/null | awk -F: '
    $1 ~ /^Filesystem volume name$/ {
        gsub(/^[ \t]+|[ \t]+$/, "", $2)
        print $2
        exit
    }
')
if [ "$label" != system ]; then
    echo "p7 label is '$label'" >&2
    exit 1
fi

got=$("$FW" scriptbin "$fix/script.bin" ctp_para ctp_name)
if [ "$got" != test_variant ]; then
    echo "scriptbin returned '$got'" >&2
    exit 1
fi

set -- $(awk '$1 == "p2" { print $2, $3 }' "$fix/mbr-got.txt")
dd if="$fix/emmc-user.img" of="$fix/p2.img" bs=512 skip="$1" count="$2" status=none
"$FW" fat "$fix/p2.img" script.bin > "$fix/script-got.bin"
cmp "$fix/script-got.bin" "$fix/script.bin"
"$FW" fat "$fix/bad/fat12-sub.img" sub/file.txt > "$fix/hello.txt"
printf 'hello' > "$fix/hello-want.txt"
cmp "$fix/hello.txt" "$fix/hello-want.txt"

for variant in test_variant other; do
    "$FW" gsl "$fix/gslX680new.ko" "$variant" "$fix/c-$variant.fw"
    python3 "$ROOT/tools/fw/extract_gsl.py" "$fix/gslX680new.ko" "$variant" "$fix/py-$variant.fw"
    cmp "$fix/c-$variant.fw" "$fix/py-$variant.fw"
    cmp "$fix/c-$variant.fw" "$fix/expected/$variant.fw"
done
"$FW" gsl "$fix/gslX680new.ko" --list > "$fix/list-c.txt"
python3 "$ROOT/tools/fw/extract_gsl.py" "$fix/gslX680new.ko" --list > "$fix/list-py.txt"
cmp "$fix/list-c.txt" "$fix/list-py.txt"

cc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -I"$ROOT/tools/fw" -o "$fix/fwtool-asan" \
    "$ROOT/tools/fw/fwtool.c" "$ROOT/tools/fw/fwutil.c" "$ROOT/tools/fw/mbr.c" \
    "$ROOT/tools/fw/fat.c" "$ROOT/tools/fw/script_bin.c" "$ROOT/tools/fw/extract_gsl.c"
ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
    UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$fix/fwtool-asan" gsl "$fix/gslX680new.ko" test_variant "$fix/asan.fw"
cmp "$fix/asan.fw" "$fix/expected/test_variant.fw"

expect_fail() {
    set +e
    ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
        UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
        "$fix/fwtool-asan" "$@" >"$fix/asan.out" 2>"$fix/asan.err"
    rc=$?
    set -e
    if [ "$rc" -eq 0 ]; then
        echo "expected non-zero: $*" >&2
        exit 1
    fi
    if grep -E 'AddressSanitizer|runtime error:' "$fix/asan.err"; then
        echo "sanitizer fault: $*" >&2
        cat "$fix/asan.err" >&2
        exit 1
    fi
}
expect_fail gsl "$fix/bad/trunc.ko" --list
expect_fail gsl "$fix/bad/badrel.ko" test_variant "$fix/no.fw"
expect_fail mbr "$fix/bad/mbr-loop.img"
expect_fail fat "$fix/bad/fat-loop.img" LOOP.BIN

ln -s "$fix/emmc-user.img" "$fix/img.link"
expect_fail mbr "$fix/img.link"
ln -s "$fix/gslX680new.ko" "$fix/ko.link"
expect_fail gsl "$fix/ko.link" --list

mkdir "$fix/as-dir"
expect_fail mbr "$fix/as-dir"
if ! grep -q 'not a regular file' "$fix/asan.err"; then
    echo "directory input did not say not a regular file" >&2
    cat "$fix/asan.err" >&2
    exit 1
fi

mkfifo "$fix/pipe"
(sleep 2 > "$fix/pipe") &
expect_fail mbr "$fix/pipe"

printf 'keep\n' > "$fix/exists.fw"
if "$FW" gsl "$fix/gslX680new.ko" test_variant "$fix/exists.fw" \
    >"$fix/excl.out" 2>"$fix/excl.err"; then
    echo "gsl overwrote an existing output file" >&2
    exit 1
fi
grep -q 'open output failed' "$fix/excl.err"
printf 'keep\n' > "$fix/exists-want.fw"
cmp "$fix/exists.fw" "$fix/exists-want.fw"

printf 'target-keep\n' > "$fix/link-target.fw"
ln -s "$fix/link-target.fw" "$fix/out.link"
if "$FW" gsl "$fix/gslX680new.ko" test_variant "$fix/out.link" \
    >"$fix/nolink.out" 2>"$fix/nolink.err"; then
    echo "gsl followed an output symlink" >&2
    exit 1
fi
grep -q 'open output failed' "$fix/nolink.err"
printf 'target-keep\n' > "$fix/link-want.fw"
cmp "$fix/link-target.fw" "$fix/link-want.fw"

if [ -f "$ROOT/out/frame/fwtool" ]; then
    info=$(file "$ROOT/out/frame/fwtool")
    printf '%s\n' "$info" | grep -q 'ELF 32-bit LSB'
    printf '%s\n' "$info" | grep -q 'ARM'
    printf '%s\n' "$info" | grep -q 'statically linked'
fi
echo "test_fwtool ok"
