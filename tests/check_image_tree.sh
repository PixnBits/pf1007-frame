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
echo "check_image_tree ok"
