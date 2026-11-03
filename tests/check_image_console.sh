#!/bin/sh
# Docker-free. Flag unset and 0: no ttyGS0 and no getty. Flag 1: each word once
# in the generated init and in the cpio list.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

count_word() {
    grep -o -F "$1" "$2" | wc -l | tr -d ' '
}

run_one() {
    flag=$1
    dir=$(mktemp -d)
    if [ "$flag" = unset ]; then
        env -u PF_DEV_CONSOLE PF_NO_FIRMWARE=1 PF_GEN_OUT="$dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
        expect=0
        bwant=0
    else
        env PF_DEV_CONSOLE="$flag" PF_NO_FIRMWARE=1 PF_GEN_OUT="$dir/out/image" \
            "$ROOT/image/initramfs/gen.sh" >/dev/null
        if [ "$flag" = 1 ]; then
            expect=1
        else
            expect=0
        fi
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
echo "check_image_console ok"
