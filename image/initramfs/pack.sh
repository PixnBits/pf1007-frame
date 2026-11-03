#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
case "$PF_GEN_OUT" in
    "$ROOT/out/image")
        if [ "$PF_DEV_CONSOLE" != 0 ] || [ -n "${PF_FIRMWARE_DIR:-}" ]; then
            echo "dev build must not pack out/image" >&2
            exit 1
        fi
        ;;
    "$ROOT/out/image-devconsole")
        if [ "$PF_DEV_CONSOLE" != 1 ] || [ -n "${PF_FIRMWARE_DIR:-}" ]; then
            echo "release build must not pack out/image-devconsole" >&2
            exit 1
        fi
        ;;
    "$ROOT/out/image-devfw")
        if [ -z "${PF_FIRMWARE_DIR:-}" ] || [ "$PF_DEV_CONSOLE" != 0 ]; then
            echo "release build must not pack out/image-devfw" >&2
            exit 1
        fi
        ;;
    "$ROOT/out/image-devconsole-devfw")
        if [ -z "${PF_FIRMWARE_DIR:-}" ] || [ "$PF_DEV_CONSOLE" != 1 ]; then
            echo "release build must not pack out/image-devconsole-devfw" >&2
            exit 1
        fi
        ;;
    *)
        echo "image initramfs pack uses out/image, out/image-devconsole, out/image-devfw, or out/image-devconsole-devfw" >&2
        exit 1
        ;;
esac
"$ROOT/image/initramfs/gen.sh"
image_docker sh image/initramfs/pack-inner.sh
echo "image-initramfs packed"
