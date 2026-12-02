#!/bin/sh
# make image-kernel. Keeps out/build/linux as an O= tree for a later module build.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"

if [ ! -f "$ROOT/image/kernel/pf1007.config" ]; then
    echo "missing image/kernel/pf1007.config" >&2
    exit 1
fi
mkdir -p "$ROOT/out/src" "$ROOT/out/build" "$ROOT/out/image"

stamp=$(hash_files "$PF_SRC_CACHE/linux" \
    "$ROOT"/image/kernel/patches/* \
    "$ROOT"/image/kernel/dts/* \
    "$ROOT/image/kernel/sunxi-mmc-no-ddr.patch" \
    "$ROOT/image/kernel/pf1007-mmc-readonly.patch" \
    "$ROOT/image/kernel/pf1007_rw_release.h" \
    "$ROOT/image/kernel/pf1007.config")
prepared=$ROOT/out/src/linux.prepared
if [ ! -d "$ROOT/out/src/linux/arch/arm" ] \
    || [ ! -f "$prepared" ] || [ "$(cat "$prepared")" != "$stamp" ]; then
    rm -rf "$ROOT/out/src/linux" "$ROOT/out/src/linux.stamp" "$ROOT/out/build/linux"
    rm -f "$prepared" "$ROOT/out/build/linux.built"
    extract_src linux "$ROOT/out/src/linux"
    image_docker sh image/kbuild-patch.sh
    printf '%s\n' "$stamp" > "$prepared"
fi

build_stamp=$(printf '%s\n%s\n%s\n%s\n' "$stamp" "$PF_SILEAD" "$IMAGE_TAG" \
    "$(image_stamp_suffix)" | sha256sum | awk '{print $1}')
built=$ROOT/out/build/linux.built
if [ -f "$built" ] && [ "$(cat "$built")" = "$build_stamp" ] \
    && [ -f "$ROOT/out/image/zImage" ] \
    && [ -f "$ROOT/out/image/sun8i-a33-pf1007-blindAM.dtb" ] \
    && [ -f "$ROOT/out/image/sun8i-a33-pf1007-emmcE.dtb" ] \
    && [ -f "$ROOT/out/image/sun8i-a33-pf1007-emmc.dtb" ] \
    && [ -f "$ROOT/out/image/sun8i-a33-pf1007-installer-ro.dtb" ] \
    && [ -x "$ROOT/out/build/linux/usr/gen_init_cpio" ]; then
    PF_CHECK_BUILT_CONFIG=1 "$ROOT/tests/check_image_kernel_config.sh"
    exit 0
fi

cp -f "$ROOT/image/kernel/pf1007.config" "$ROOT/out/build/pf1007.fragment"
if [ "$PF_SILEAD" = y ]; then
    grep -q '^CONFIG_TOUCHSCREEN_SILEAD=m$' "$ROOT/out/build/pf1007.fragment"
    sed -i 's/^CONFIG_TOUCHSCREEN_SILEAD=m$/CONFIG_TOUCHSCREEN_SILEAD=y/' \
        "$ROOT/out/build/pf1007.fragment"
    grep -q '^CONFIG_TOUCHSCREEN_SILEAD=y$' "$ROOT/out/build/pf1007.fragment"
else
    grep -q '^CONFIG_TOUCHSCREEN_SILEAD=m$' "$ROOT/out/build/pf1007.fragment"
fi
# The committed fragment is unchanged.
grep -q '^CONFIG_TOUCHSCREEN_SILEAD=m$' "$ROOT/image/kernel/pf1007.config"

rm -f "$built"
image_docker sh image/kbuild-inner.sh
PF_CHECK_BUILT_CONFIG=1 "$ROOT/tests/check_image_kernel_config.sh"
printf '%s\n' "$build_stamp" > "$built"
echo "image-kernel ok"
