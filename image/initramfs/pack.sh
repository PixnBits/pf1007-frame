#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
case "$PF_GEN_OUT" in
    "$ROOT/out/image")
        # mutation-anchor: pack-image-dev
        if [ "$PF_DEV_CONSOLE" != 0 ] || [ -n "${PF_FIRMWARE_DIR:-}" ]; then
            echo "dev build must not pack out/image" >&2
            exit 1
        fi
        # mutation-anchor: pack-image-dev-end
        ;;
    "$ROOT/out/image-devconsole")
        # mutation-anchor: pack-devconsole
        if [ "$PF_DEV_CONSOLE" != 1 ] || [ -n "${PF_FIRMWARE_DIR:-}" ]; then
            echo "release build must not pack out/image-devconsole" >&2
            exit 1
        fi
        # mutation-anchor: pack-devconsole-end
        ;;
    "$ROOT/out/image-devfw")
        # mutation-anchor: pack-devfw
        if [ -z "${PF_FIRMWARE_DIR:-}" ] || [ "$PF_DEV_CONSOLE" != 0 ]; then
            echo "release build must not pack out/image-devfw" >&2
            exit 1
        fi
        # mutation-anchor: pack-devfw-end
        ;;
    "$ROOT/out/image-devconsole-devfw")
        # mutation-anchor: pack-devconsole-devfw
        if [ -z "${PF_FIRMWARE_DIR:-}" ] || [ "$PF_DEV_CONSOLE" != 1 ]; then
            echo "release build must not pack out/image-devconsole-devfw" >&2
            exit 1
        fi
        # mutation-anchor: pack-devconsole-devfw-end
        ;;
    *)
        # mutation-anchor: pack-other
        echo "image initramfs pack uses out/image, out/image-devconsole, out/image-devfw, or out/image-devconsole-devfw" >&2
        exit 1
        # mutation-anchor: pack-other-end
        ;;
esac
"$ROOT/image/initramfs/gen.sh"
image_docker sh image/initramfs/pack-inner.sh
echo "image-initramfs packed"
