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
    image docker docs/BUILD-IMAGE.md \
    docs/plans/2026-11-03-0002-feat-image-build-inputs-plan.md; then
    echo "secret or host-path pattern in image inputs" >&2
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
for script in image/kbuild.sh image/ubuild.sh image/userspace.sh; do
    if ! grep -q 'image_stamp_suffix' "$script"; then
        echo "$script does not use image_stamp_suffix" >&2
        exit 1
    fi
done
echo "check_image_tree ok"
