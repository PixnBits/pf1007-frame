#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)

# Mode check for the four output directories. PF_PACK_CHECK_ONLY=1 runs only
# this check and exits. It does not source the image setup and does not write.
pack_refuse_out_mode() {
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
}

if [ "${PF_PACK_CHECK_ONLY:-}" = 1 ]; then
    pack_refuse_out_mode
    exit 0
fi
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
pack_refuse_out_mode
"$ROOT/image/initramfs/gen.sh"
image_docker sh image/initramfs/pack-inner.sh
# mutation-anchor: pack-layout-env
if ! image_assert_layout_env_cpio "$PF_GEN_OUT/initramfs/initrd.cpio" \
    "$ROOT/image/installer/lib/mbr-layout.env"; then
    echo "initrd missing mbr-layout.env" >&2
    exit 1
fi
# mutation-anchor: pack-layout-env-end
# mutation-anchor: pack-addp3
if ! image_assert_addp3_cpio "$PF_GEN_OUT/initramfs/initrd.cpio" \
    "$ROOT/out/frame/addp3"; then
    echo "initrd missing pf1007-addp3" >&2
    exit 1
fi
# mutation-anchor: pack-addp3-end
# mutation-anchor: pack-debugfs
if ! image_assert_debugfs_cpio "$PF_GEN_OUT/initramfs/initrd.cpio" \
    "$ROOT/out/image/debugfs"; then
    echo "initrd missing debugfs" >&2
    exit 1
fi
# mutation-anchor: pack-debugfs-end
echo "image-initramfs packed"
