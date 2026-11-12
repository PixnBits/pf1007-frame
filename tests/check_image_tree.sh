#!/bin/sh
# No prebuilt blobs under image/, and no host paths or secrets in the new tree.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
found=$(find image -type f \( -name '*.bin' -o -name '*.fw' -o -name '*.ko' -o -name '*.img' \) -print)
if [ -n "$found" ]; then
    echo "$found" >&2
    exit 1
fi
if grep -RInE '/home/|psk=|wpa_passphrase|([0-9a-f]{2}:){5}[0-9a-f]{2}' \
    image docker docs/BUILD-IMAGE.md docs/FIRMWARE.md docs/THIRD-PARTY.md \
    docs/plans/2026-11-03-0002-feat-image-build-inputs-plan.md \
    docs/plans/2026-11-03-0301-feat-aic8800-submodule-plan.md \
    tools/fw tools/dev tests/fw; then
    echo "secret or host-path pattern in image inputs" >&2
    exit 1
fi
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
if ! image_cpio_forbidden_lines image/initramfs/list.txt.in; then
    echo "firmware path in cpio template" >&2
    exit 1
fi
if ! image_assert_update_cpio_list image/initramfs/list.txt.in; then
    exit 1
fi
# A later commit must not reuse a zImage, U-Boot, or BusyBox from an older time.
suffix_fn=$(sed -n '/^image_stamp_suffix()/,/^}/p' image/common.sh)
if [ -z "$suffix_fn" ]; then
    echo "image_stamp_suffix missing" >&2
    exit 1
fi
for key in SOURCE_DATE_EPOCH KBUILD_BUILD_TIMESTAMP PF_BUILD_SHA; do
    if ! printf '%s\n' "$suffix_fn" | grep -q "$key"; then
        echo "image_stamp_suffix missing $key" >&2
        exit 1
    fi
done
for script in image/kbuild.sh image/ubuild.sh image/userspace.sh image/wifi-modules.sh image/envtools.sh; do
    if ! grep -q 'image_stamp_suffix' "$script"; then
        echo "$script does not use image_stamp_suffix" >&2
        exit 1
    fi
done
for f in image/common.sh image/kbuild-inner.sh image/wifi-modules-inner.sh; do
    if ! grep -q 'KBUILD_BUILD_VERSION=1' "$f"; then
        echo "$f does not pin KBUILD_BUILD_VERSION at 1" >&2
        exit 1
    fi
done
if ! grep -q -- '-e KBUILD_BUILD_VERSION=' image/common.sh; then
    echo "image docker env does not pass KBUILD_BUILD_VERSION" >&2
    exit 1
fi
echo "check_image_tree ok"
