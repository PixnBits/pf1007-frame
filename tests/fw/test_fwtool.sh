#!/bin/sh
# Host fwtool checks. Fixtures are generated under TMPDIR. No firmware is committed.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
make -C "$ROOT" out/host/fwtool >/dev/null
FW=$ROOT/out/host/fwtool
fix=$(mktemp -d)
pf_tmp_register "$fix"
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
    "$ROOT"/tools/fw/fwtool.c "$ROOT"/tools/fw/fwutil.c "$ROOT"/tools/fw/mbr.c \
    "$ROOT"/tools/fw/fat.c "$ROOT"/tools/fw/script_bin.c "$ROOT"/tools/fw/extract_gsl.c \
    "$ROOT"/tools/fw/ext4.c "$ROOT"/tools/fw/ext4map.c "$ROOT"/tools/fw/bootpkg.c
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
expect_fail mbr "$fix/bad/mbr-chain-cycle.img"
expect_fail mbr "$fix/bad/mbr-chain-long.img"
expect_fail mbr "$fix/bad/mbr-ebr-extra.img"
expect_fail mbr "$fix/bad/mbr-ebr-data-link.img"
expect_fail mbr "$fix/bad/mbr-ebr-bad-sig.img"
expect_fail mbr "$fix/bad/mbr-logical-overlap.img"
expect_fail mbr "$fix/bad/mbr-logical-primary.img"
expect_fail mbr "$fix/bad/mbr-logical-ebr.img"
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

expect_msg() {
    msg=$1
    shift
    set +e
    "$FW" "$@" >"$fix/msg.out" 2>"$fix/msg.err"
    rc=$?
    set -e
    if [ "$rc" -eq 0 ]; then
        echo "expected failure: $*" >&2
        cat "$fix/msg.err" >&2
        exit 1
    fi
    if ! grep -q -- "$msg" "$fix/msg.err"; then
        echo "missing '$msg' for: $*" >&2
        cat "$fix/msg.err" >&2
        exit 1
    fi
}

"$FW" mbr "$fix/bad/mbr-clamp.img" > "$fix/clamp.txt"
grep -qx 'p1 90 10 0b clamped' "$fix/clamp.txt"
expect_msg "partition exceeds image" mbr "$fix/bad/mbr-start-past.img"
expect_msg "partition exceeds image" mbr "$fix/bad/mbr-at-eof.img"
expect_msg "partition overlap" mbr "$fix/bad/mbr-overlap.img"
expect_msg "partition overlap" mbr "$fix/bad/mbr-logical-overlap.img"
expect_msg "partition overlap" mbr "$fix/bad/mbr-logical-primary.img"
expect_msg "partition overlap" mbr "$fix/bad/mbr-logical-ebr.img"
expect_msg "extended chain loop" mbr "$fix/bad/mbr-loop.img"
expect_msg "extended chain loop" mbr "$fix/bad/mbr-chain-cycle.img"
expect_msg "extended chain too long" mbr "$fix/bad/mbr-chain-long.img"
expect_msg "EBR has extra entries" mbr "$fix/bad/mbr-ebr-extra.img"
expect_msg "extended link has a data type" mbr "$fix/bad/mbr-ebr-data-link.img"
expect_msg "bad MBR signature" mbr "$fix/bad/mbr-ebr-bad-sig.img"
expect_msg "partition overlaps MBR" mbr "$fix/bad/mbr-lba0.img"
set -- $(cat "$fix/bad/extent-next.txt")
expect_msg "block map out of range" ext4map "$fix/bad/extent-next.img" "$1" "$2" \
    /vendor/modules/aic_userconfig_8800dc.txt
set -- $(cat "$fix/bad/extent-big.txt")
expect_msg "file is too large" ext4map "$fix/bad/extent-big.img" "$1" "$2" \
    /vendor/modules/aic_userconfig_8800dc.txt
set -- $(cat "$fix/bad/symlink.txt")
expect_msg "not a regular file" ext4map "$fix/bad/symlink.img" "$1" "$2" \
    /vendor/modules/aic_userconfig_8800dc.txt
set -- $(awk '$1 == "p7" { print $2, $3 }' "$fix/mbr-got.txt")
"$FW" ext4map "$fix/emmc-user.img" "$1" "$2" /vendor/modules/fw_adid_8800dc_u02h.bin
expect_msg "block map out of range" ext4map "$fix/bad/ext4-classic.img" 0 8192 \
    /vendor/modules/aic_userconfig_8800dc.txt
expect_msg "inline data" ext4map "$fix/bad/ext4-inline.img" 0 8192 \
    /vendor/modules/aic_userconfig_8800dc.txt
expect_msg "bad ext4" ext4map "$fix/bad/ext4-entries.img" 0 8192 \
    /vendor/modules/aic_userconfig_8800dc.txt
expect_msg "block map out of range" ext4map "$fix/bad/ext4-index.img" 0 8192 \
    /vendor/modules/aic_userconfig_8800dc.txt
expect_msg "bad path" ext4map "$fix/emmc-user.img" "$1" "$2" vendor/modules/fw_adid_8800dc_u02h.bin
"$FW" mbr "$fix/legacy-shape.img" > "$fix/legacy-mbr.txt"
cmp "$fix/legacy-mbr.txt" "$fix/legacy-mbr-expect.txt"
set -- $(cat "$fix/legacy-boot.txt")
"$FW" bootpkg "$fix/legacy-shape.img" "$1" > "$fix/legacy-boot.out"
printf '%s\n' "$("$FW" scriptbin "$fix/legacy-boot.out" ctp_para ctp_name)" | grep -qx test_variant

set -- $(cat "$fix/bad/ext4-oversize.txt")
expect_msg "ext4 exceeds partition" ext4 "$fix/bad/ext4-oversize.img" "$1" "$2"
"$FW" mbr "$fix/bad/trunc-system.img" > "$fix/trunc-mbr.txt"
set -- $(awk '$1 == "p7" { print $2, $3, $5 }' "$fix/trunc-mbr.txt")
if [ "$3" != clamped ]; then
    echo "truncated system partition was not clamped" >&2
    cat "$fix/trunc-mbr.txt" >&2
    exit 1
fi
expect_msg "past end of image" ext4 "$fix/bad/trunc-system.img" "$1" "$2"
set -- $(awk '$1 == "p7" { print $2, $3 }' "$fix/mbr-got.txt")
label=$("$FW" ext4 "$fix/emmc-user.img" "$1" "$2")
if [ "$label" != system ]; then
    echo "in-place ext4 label is '$label'" >&2
    exit 1
fi

"$FW" fat "$fix/fat-oversize.img" script.bin > "$fix/fat-over.out" 2>"$fix/fat-over.err"
cmp "$fix/fat-over.out" "$fix/script.bin"
grep -q 'oversized BPB' "$fix/fat-over.err"
"$FW" fat "$fix/fat-oversize.img" script.bin 0 4103 > "$fix/fat-over2.out" 2>"$fix/fat-over2.err"
cmp "$fix/fat-over2.out" "$fix/script.bin"
expect_msg "outside partition" fat "$fix/bad/fat-outside.img" script.bin 128 100
grep -q 'oversized BPB' "$fix/msg.err"

"$FW" bootpkg "$fix/bad/boot-default.img" > "$fix/boot.out" 2>"$fix/boot.err"
printf '%s\n' "$("$FW" scriptbin "$fix/boot.out" ctp_para ctp_name)" | grep -qx test_variant
if "$FW" bootpkg "$fix/bad/boot-offset.img" >"$fix/boot-scan.out" 2>"$fix/boot-scan.err"; then
    echo "boot package scan found a non-default offset" >&2
    exit 1
fi
grep -q 'past end of image' "$fix/boot-scan.err"
"$FW" bootpkg "$fix/bad/boot-offset.img" 65536 > "$fix/boot-off.out"
printf '%s\n' "$("$FW" scriptbin "$fix/boot-off.out" ctp_para ctp_name)" | grep -qx test_variant
expect_msg "bad offset" bootpkg "$fix/bad/boot-offset.img" 65537
expect_msg "bad magic" bootpkg "$fix/bad/boot-bad-magic.img" 0
expect_msg "bad align" bootpkg "$fix/bad/boot-bad-align.img" 0
expect_msg "bad length" bootpkg "$fix/bad/boot-bad-length.img" 0
expect_msg "past end of image" bootpkg "$fix/bad/boot-past-eof.img" 0
expect_msg "overlaps partition" bootpkg "$fix/bad/boot-overlap.img" 0
expect_msg "overlaps partition" bootpkg "$fix/bad/boot-overlap-logical.img"
set -- $(cat "$fix/bad/boot-overlap-ebr.txt")
expect_msg "overlaps partition" bootpkg "$fix/bad/boot-overlap-ebr.img" "$1"
expect_msg "bad uboot_length" bootpkg "$fix/bad/boot-bad-uboot.img" 0
expect_msg "bad checksum" bootpkg "$fix/bad/boot-bad-sum.img" 0
expect_msg "bad section count" bootpkg "$fix/bad/boot-bad-script.img" 0
expect_msg "bad MBR signature" bootpkg "$fix/bad/boot-bad-mbr.img"

expect_fail bootpkg "$fix/bad/boot-default.img" 1
expect_fail bootpkg "$fix/bad/boot-bad-magic.img" 0
expect_fail bootpkg "$fix/bad/boot-bad-align.img" 0
expect_fail bootpkg "$fix/bad/boot-bad-length.img" 0
expect_fail bootpkg "$fix/bad/boot-past-eof.img" 0
expect_fail bootpkg "$fix/bad/boot-overlap.img" 0
expect_fail bootpkg "$fix/bad/boot-overlap-logical.img"
set -- $(cat "$fix/bad/boot-overlap-ebr.txt")
expect_fail bootpkg "$fix/bad/boot-overlap-ebr.img" "$1"
expect_fail bootpkg "$fix/bad/boot-bad-uboot.img" 0
expect_fail bootpkg "$fix/bad/boot-bad-sum.img" 0
expect_fail bootpkg "$fix/bad/boot-bad-script.img" 0
expect_fail bootpkg "$fix/bad/boot-align0.img" 0
expect_fail bootpkg "$fix/bad/boot-bad-mbr.img"
expect_fail bootpkg "$fix/img.link"
expect_fail mbr "$fix/bad/mbr-start-past.img"
expect_fail fat "$fix/bad/fat-outside.img" script.bin 128 100
expect_fail ext4 "$fix/bad/ext4-oversize.img" 64 1
expect_fail mbr "$fix/bad/mbr-lba0.img"
expect_fail ext4map "$fix/bad/extent-next.img" 64 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/extent-big.img" 64 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/symlink.img" 64 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/ext4-classic.img" 0 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/ext4-inline.img" 0 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/ext4-entries.img" 0 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/ext4-index.img" 0 8192 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/ext4-short.img" 0 1 /vendor/modules/aic_userconfig_8800dc.txt
expect_fail ext4map "$fix/bad/ext4-magic.img" 0 8 /vendor/modules/aic_userconfig_8800dc.txt
set -- $(awk '$1 == "p7" { print $2, $3 }' "$fix/mbr-got.txt")
ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
    UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$fix/fwtool-asan" ext4map "$fix/emmc-user.img" "$1" "$2" \
    /vendor/modules/fw_adid_8800dc_u02h.bin
ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
    UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$fix/fwtool-asan" bootpkg "$fix/bad/boot-default.img" > "$fix/asan-boot.out"
printf '%s\n' "$("$fix/fwtool-asan" scriptbin "$fix/asan-boot.out" ctp_para ctp_name)" | grep -qx test_variant
set -- $(cat "$fix/legacy-boot.txt")
"$fix/fwtool-asan" mbr "$fix/legacy-shape.img" > "$fix/asan-legacy.txt"
cmp "$fix/asan-legacy.txt" "$fix/legacy-mbr-expect.txt"
"$fix/fwtool-asan" bootpkg "$fix/legacy-shape.img" "$1" > "$fix/asan-legacy-boot.out"
printf '%s\n' "$("$fix/fwtool-asan" scriptbin "$fix/asan-legacy-boot.out" ctp_para ctp_name)" | grep -qx test_variant

if [ -f "$ROOT/out/frame/fwtool" ]; then
    info=$(file "$ROOT/out/frame/fwtool")
    case "$info" in
        *ELF*)
            printf '%s\n' "$info" | grep -q 'ELF 32-bit LSB'
            printf '%s\n' "$info" | grep -q 'ARM'
            printf '%s\n' "$info" | grep -q 'statically linked'
            ;;
    esac
fi
echo "test_fwtool ok"
