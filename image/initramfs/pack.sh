#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
case "$PF_GEN_OUT" in
    "$ROOT/out/image")
        if [ "$PF_DEV_CONSOLE" != 0 ]; then
            echo "dev console build must not pack out/image" >&2
            exit 1
        fi
        ;;
    "$ROOT/out/image-devconsole")
        if [ "$PF_DEV_CONSOLE" != 1 ]; then
            echo "release build must not pack out/image-devconsole" >&2
            exit 1
        fi
        ;;
    *)
        echo "image initramfs pack uses out/image or out/image-devconsole" >&2
        exit 1
        ;;
esac
"$ROOT/image/initramfs/gen.sh"
image_docker sh image/initramfs/pack-inner.sh
echo "image-initramfs packed"
