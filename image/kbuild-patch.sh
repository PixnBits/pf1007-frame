#!/bin/sh
# Apply the kernel patches inside the pinned image. Each one is dry-run
# with no fuzz, then applied.
set -eu
cd /src
src=/src/out/src/linux
[ -d "$src/arch/arm" ]

apply_one() {
    pf=$1
    do_apply=$2
    log=$(patch -d "$src" -p1 --dry-run -F0 --forward -i "$pf" 2>&1) || {
        printf '%s\n' "$log" >&2
        echo "patch dry-run failed: $pf" >&2
        exit 1
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        echo "patch needs fuzz or offset: $pf" >&2
        exit 1
    fi
    if [ "$do_apply" = apply ]; then
        patch -d "$src" -p1 -F0 --forward -i "$pf" >/dev/null
    fi
    echo "patch ok $pf"
}

apply_one /src/image/kernel/sunxi-mmc-no-ddr.patch apply
apply_one /src/image/kernel/pf1007-mmc-readonly.patch apply
cp -f /src/image/kernel/pf1007_rw_release.h "$src/drivers/mmc/core/pf1007_rw_release.h"
while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
        '' | \#*) continue ;;
    esac
    apply_one "/src/image/kernel/patches/$line" apply
done < /src/image/kernel/patches/series
cp -a /src/image/kernel/dts/. "$src/arch/arm/boot/dts/allwinner/"
echo "dts copied"
