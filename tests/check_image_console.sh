#!/bin/sh
# Docker-free. Flag unset and 0: no ttyGS0 and no getty. Flag 1: each word once
# in the generated init and in the cpio list.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/fw/lib.sh"

count_word() {
    grep -o -F "$1" "$2" | wc -l | tr -d ' '
}

run_one() {
    flag=$1
    dir=$(mktemp -d)
    pf_tmp_register "$dir"
    stub_list_sources "$ROOT" "$dir/out/image"
    if [ "$flag" = unset ]; then
        env -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
        expect=0
        bwant=0
    elif [ "$flag" = 1 ]; then
        env PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
        expect=1
        bwant=1
    else
        env -u PF_DEV_CONSOLE_CONFIRM PF_DEV_CONSOLE="$flag" PF_NO_FIRMWARE=1 \
            PF_GEN_OUT="$dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
        expect=0
        bwant=$flag
    fi
    init=$dir/out/image/initramfs/init
    list=$dir/out/image/initramfs/list.txt
    info=$dir/out/image/p1/BUILDINFO
    for word in ttyGS0 getty; do
        for f in "$init" "$list"; do
            n=$(count_word "$word" "$f")
            if [ "$n" != "$expect" ]; then
                echo "PF_DEV_CONSOLE=$flag $word count $n want $expect in $f" >&2
                exit 1
            fi
        done
    done
    for word in setsid /bin/sh; do
        n=$(count_word "$word" "$init")
        if [ "$n" != "$expect" ]; then
            echo "PF_DEV_CONSOLE=$flag shell route $word count $n want $expect" >&2
            exit 1
        fi
    done
    grep -q "^PF_DEV_CONSOLE=$bwant$" "$info"
    grep -q "^PF_DEV_CONSOLE=$bwant$" "$dir/out/image/initramfs/pf1007-build"
    if ! image_cpio_forbidden_lines "$list"; then
        echo "firmware path in cpio list" >&2
        exit 1
    fi
    grep -q -F 'pf-standalone.sh' "$init"
    grep -q -F 'head -c 4096000' "$init"
    for bad in pf_wifi fbbars /bin/pfshow /bin/pfcal /bin/pfslide /bin/pfmeasure /bin/evdump /bin/pfinfo; do
        if grep -q -F "$bad" "$init"; then
            echo "removed block still present: $bad" >&2
            exit 1
        fi
    done
    rm -rf "$dir"
    echo "console $flag ok"
}

run_one unset
run_one 0
run_one 1

# Environment-only 1 is refused at parse time. The command line is allowed
# and names the dev-console output directory. image-gen only runs gen.sh.
err=$(mktemp)
pf_tmp_register "$err"
log=$(mktemp)
pf_tmp_register "$log"
if env -u PF_DEV_CONSOLE_CONFIRM PF_DEV_CONSOLE=1 \
    make -C "$ROOT" -n image-gen >"$log" 2>"$err"; then
    echo "env PF_DEV_CONSOLE=1 was allowed" >&2
    exit 1
fi
if ! grep -q 'pass PF_DEV_CONSOLE=1 on the make command line' "$err"; then
    echo "missing command-line refusal" >&2
    cat "$err" >&2
    exit 1
fi
env -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM -u PF_GEN_OUT -u PF_GEN_REL \
    make -C "$ROOT" -n image-gen >"$log"
if grep -q 'image-devconsole' "$log"; then
    echo "default image-gen names the dev-console directory" >&2
    cat "$log" >&2
    exit 1
fi
if ! grep -F "PF_GEN_OUT='$ROOT/out/image'" "$log" >/dev/null; then
    echo "default image-gen does not name out/image" >&2
    cat "$log" >&2
    exit 1
fi
env -u PF_GEN_OUT -u PF_GEN_REL \
    make -C "$ROOT" -n image-gen PF_DEV_CONSOLE=1 >"$log"
if ! grep -F "PF_DEV_CONSOLE_CONFIRM='1'" "$log" >/dev/null; then
    echo "command-line image-gen did not confirm" >&2
    cat "$log" >&2
    exit 1
fi
if ! grep -F "PF_GEN_OUT='$ROOT/out/image-devconsole'" "$log" >/dev/null; then
    echo "command-line image-gen does not name out/image-devconsole" >&2
    cat "$log" >&2
    exit 1
fi

dir=$(mktemp -d)
pf_tmp_register "$dir"
if env -u PF_DEV_CONSOLE_CONFIRM PF_DEV_CONSOLE=1 PF_NO_FIRMWARE=1 \
    PF_GEN_OUT="$dir/direct" "$ROOT/image/initramfs/gen.sh" >"$log" 2>"$err"; then
    echo "direct PF_DEV_CONSOLE=1 without confirm was allowed" >&2
    exit 1
fi
if ! grep -q 'pass PF_DEV_CONSOLE=1 on the make command line' "$err"; then
    echo "direct run missing command-line refusal" >&2
    cat "$err" >&2
    exit 1
fi

release_init=$ROOT/out/image/initramfs/init
if [ -f "$release_init" ]; then
    cp "$release_init" "$dir/release-init"
fi
dev_root=$ROOT/out/image-devconsole
if [ -d "$dev_root" ]; then
    find "$dev_root" -type f -print | LC_ALL=C sort > "$dir/dev-before"
else
    : > "$dir/dev-before"
fi
stub_list_sources "$ROOT" "$dir/genout"
# Synthetic eMMC U-Boot: valid SPL header and checksum, not a real build.
python3 - "$dir/genout/u-boot-emmc.bin" << 'PY'
import struct, sys
STAMP = 0x5F0A6C39
length = 0x2000
p = bytearray(0x8010)
p[4:12] = b"eGON.BT0"
struct.pack_into("<I", p, 0x10, length)
p[0x20] = 1
for i in range(length, 0x8000):
    p[i] = 0xFF
struct.pack_into(">I", p, 0x8000, 0x27051956)
total = 0
for off in range(0, length, 4):
    word = STAMP if off == 0xC else struct.unpack_from("<I", p, off)[0]
    total = (total + word) & 0xFFFFFFFF
struct.pack_into("<I", p, 0xC, total)
open(sys.argv[1], "wb").write(p)
PY
# Run gen.sh directly with the env the make rule passes (the checks above
# cover the make wiring). The make rule also requires the committed boot0 pin,
# which a synthetic fixture can never match; the fixture is hashed instead.
PF_DEV_CONSOLE=1 PF_DEV_CONSOLE_CONFIRM=1 PF_GEN_OUT="$dir/genout" \
    PF_FIRMWARE_DIR='' PF_FIRMWARE_CONFIRM='' PF_EMMC_TARGET=install \
    PF_EMMC_BOOT0=uboot "$ROOT/image/initramfs/gen.sh"
if ! grep -q getty "$dir/genout/initramfs/init"; then
    echo "image-gen did not write a getty init under PF_GEN_OUT" >&2
    exit 1
fi
if [ -f "$dir/release-init" ]; then
    cmp "$dir/release-init" "$release_init"
else
    if [ -f "$release_init" ]; then
        echo "image-gen created the release init" >&2
        exit 1
    fi
fi
if [ -d "$dev_root" ]; then
    find "$dev_root" -type f -print | LC_ALL=C sort > "$dir/dev-after"
else
    : > "$dir/dev-after"
fi
cmp "$dir/dev-before" "$dir/dev-after"
rm -rf "$dir"
rm -f "$err" "$log"
echo "console make gate ok"
echo "check_image_console ok"
