#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
if [ "$PF_GEN_OUT" != "$ROOT/out/image" ]; then
    echo "image initramfs pack uses out/image" >&2
    exit 1
fi
"$ROOT/image/initramfs/gen.sh"
image_docker sh image/initramfs/pack-inner.sh
echo "image-initramfs packed"
