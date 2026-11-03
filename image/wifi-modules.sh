#!/bin/sh
# Build aic8800_bsp.ko and aic8800_fdrv.ko from the pinned archive plus
# image/patches/aic8800. The submodule checkout is not modified.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
"$ROOT/image/fetch.sh"

if [ ! -f "$ROOT/out/build/linux.built" ] \
    || [ ! -f "$ROOT/out/build/linux/include/config/kernel.release" ]; then
    echo "missing kernel build (run make image-kernel)" >&2
    exit 1
fi

tar=$PF_SRC_CACHE/aic8800.tar
sum=$(awk '$1 == "aic8800-tar" { print $3; exit }' "$ROOT/image/sources.lock")
if [ ! -f "$tar" ] || [ -z "$sum" ]; then
    echo "missing aic8800.tar (run image/fetch.sh)" >&2
    exit 1
fi
got=$(sha256sum "$tar" | awk '{print $1}')
if [ "$got" != "$sum" ]; then
    echo "sha256 mismatch for cached aic8800.tar" >&2
    exit 1
fi

stamp=$(hash_files "$tar" \
    "$ROOT"/image/patches/aic8800/*.patch \
    "$ROOT/image/patches/aic8800/series" \
    "$ROOT/image/wifi-modules-inner.sh")
stamp_id=$(printf '%s\n%s\n%s\n%s\n' "$stamp" "$IMAGE_TAG" \
    "$(image_stamp_suffix)" "$(cat "$ROOT/out/build/linux.built")" | sha256sum | awk '{print $1}')
built=$ROOT/out/build/aic8800.built
bsp=$ROOT/out/image/modules/aic8800_bsp.ko
fdrv=$ROOT/out/image/modules/aic8800_fdrv.ko
if [ -f "$built" ] && [ "$(cat "$built")" = "$stamp_id" ] \
    && [ -f "$bsp" ] && [ -f "$fdrv" ]; then
    image_assert_no_firmware "$ROOT/out/image/modules" 0
    "$ROOT/tests/check_wifi_modules.sh"
    echo "wifi-modules cached"
    exit 0
fi

stage=$(mktemp -d "${TMPDIR:-/tmp}/aic8800-extract.XXXXXX")
cleanup() {
    rm -rf "$stage"
}
trap cleanup EXIT
tar -xf "$tar" -C "$stage" \
    aic8800/src/SDIO/driver_fw/driver/aic8800/Kconfig \
    aic8800/src/SDIO/driver_fw/driver/aic8800/Makefile \
    aic8800/src/SDIO/driver_fw/driver/aic8800/aic8800_bsp \
    aic8800/src/SDIO/driver_fw/driver/aic8800/aic8800_fdrv
src=$stage/aic8800/src/SDIO/driver_fw/driver/aic8800
for need in Kconfig Makefile aic8800_bsp aic8800_fdrv; do
    if [ ! -e "$src/$need" ]; then
        echo "archive missing driver/$need" >&2
        exit 1
    fi
done
leaked=$(find "$stage" \( -type d -name fw -o -type d -name firmware \
    -o -type f \( -name '*.fw' -o -name '*.bin' -o -name 'fmacfw*' -o -name '*aic_userconfig*' \) \
    \) -print)
if [ -n "$leaked" ]; then
    echo "firmware extracted from aic8800 archive" >&2
    printf '%s\n' "$leaked" >&2
    exit 1
fi
rm -rf "$ROOT/out/build/aic8800"
mkdir -p "$ROOT/out/build/aic8800"
cp -a "$src/." "$ROOT/out/build/aic8800/"
rm -rf "$stage"
trap - EXIT

while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
        '' | \#*) continue ;;
    esac
    apply_patch "$ROOT/out/build/aic8800" "$ROOT/image/patches/aic8800/$line" 1
done < "$ROOT/image/patches/aic8800/series"

rm -f "$built"
mkdir -p "$ROOT/out/image/modules"
image_docker sh image/wifi-modules-inner.sh
image_assert_no_firmware "$ROOT/out/image/modules" 0
"$ROOT/tests/check_wifi_modules.sh"
printf '%s\n' "$stamp_id" > "$built"
echo "wifi-modules ok"
