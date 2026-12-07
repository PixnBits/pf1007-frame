#!/bin/sh
# Assemble the boot partition under PF_GEN_OUT (out/image, or
# out/image-devconsole when the dev console is on). SHA256SUMS is written last.
set -eu
# Belt. Each path below is also chmod'd so the caller umask cannot
# change a p1 inode. umask cannot add bits a copied source lacks.
umask 022
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)

# After p1 is assembled. --check-links runs only this and does not write.
pack_assert_links_after() {
    # mutation-anchor: tree-links-pack-after
    if ! pf_assert_tree_no_links "$OUT"; then
        exit 1
    fi
    # mutation-anchor: tree-links-pack-after-end
}

if [ "${1:-}" = "--check-links" ]; then
    OUT=${2:?}
    PF_GEN_OUT=$OUT
    # shellcheck disable=SC1091
    . "$ROOT/image/common.sh"
    pack_assert_links_after
    exit 0
fi

# shellcheck disable=SC1091
. "$ROOT/image/common.sh"
# Kernel, U-Boot, and the FEL stub do not depend on the dev console. The
# initramfs and the boot partition do, and those follow PF_GEN_OUT.
BIN=$ROOT/out/image
OUT=$PF_GEN_OUT
for f in zImage sun8i-a33-pf1007-blindAM.dtb \
    sun8i-a33-pf1007-installer-ro.dtb \
    sun8i-a33-pf1007-emmc.dtb \
    u-boot-sunxi-with-spl.bin fel-sdboot.sunxi; do
    if [ ! -f "$BIN/$f" ]; then
        echo "missing $BIN/$f" >&2
        exit 1
    fi
done
for f in uInitrd initramfs/pf1007-build; do
    if [ ! -f "$OUT/$f" ]; then
        echo "missing $OUT/$f" >&2
        exit 1
    fi
done
# mutation-anchor: tree-links-pack-before
if ! pf_assert_tree_no_links "$OUT"; then
    exit 1
fi
# mutation-anchor: tree-links-pack-before-end
pack_gates_ok=0
pack_bin_gate_failed=0
pack_cleanup() {
    if [ "$pack_gates_ok" = 1 ]; then
        return 0
    fi
    # mutation-anchor: pack-p1-cleanup
    rm -rf "$OUT/p1"
    # mutation-anchor: pack-p1-cleanup-end
    if [ "$pack_bin_gate_failed" = 1 ] && [ "$BIN" != "$OUT" ]; then
        # mutation-anchor: pack-bin-p1-cleanup
        rm -rf "$BIN/p1"
        # mutation-anchor: pack-bin-p1-cleanup-end
    fi
}
rm -rf "$OUT/p1"
mkdir -p "$OUT/p1/pfboot"
pf_populate_chmod 0755 "$OUT/p1" "$OUT/p1/pfboot"
trap pack_cleanup EXIT
image_docker mkimage -A arm -O linux -T script -C none -n pf1007-sd \
    -d image/boot/boot.cmd "$PF_GEN_REL/p1/boot.scr"
pf_populate_chmod 0644 "$OUT/p1/boot.scr"
image_docker mkimage -A arm -O linux -T script -C none -n pf1007-emmc \
    -d image/boot/boot-emmc.cmd "$PF_GEN_REL/boot-emmc.scr"
chmod 0644 "$OUT/boot-emmc.scr"
cp -f "$OUT/boot-emmc.scr" "$OUT/p1/boot-emmc.scr"
pf_populate_chmod 0644 "$OUT/p1/boot-emmc.scr"
cp -f "$BIN/zImage" "$OUT/p1/zImage"
# The boot partition stores the kernel image executable.
pf_populate_chmod 0755 "$OUT/p1/zImage"
cp -f "$BIN/sun8i-a33-pf1007-blindAM.dtb" "$OUT/p1/sun8i-a33-pf1007-blindAM.dtb"
pf_populate_chmod 0644 "$OUT/p1/sun8i-a33-pf1007-blindAM.dtb"
cp -f "$BIN/sun8i-a33-pf1007-installer-ro.dtb" "$OUT/p1/sun8i-a33-pf1007-installer-ro.dtb"
pf_populate_chmod 0644 "$OUT/p1/sun8i-a33-pf1007-installer-ro.dtb"
cp -f "$BIN/sun8i-a33-pf1007-emmc.dtb" "$OUT/p1/sun8i-a33-pf1007-emmc.dtb"
pf_populate_chmod 0644 "$OUT/p1/sun8i-a33-pf1007-emmc.dtb"
mkdir -p "$OUT/p1/firstboot"
pf_populate_chmod 0755 "$OUT/p1/firstboot"
printf '1\n' > "$OUT/p1/firstboot/.present"
pf_populate_chmod 0644 "$OUT/p1/firstboot/.present"
cp -f "$OUT/uInitrd" "$OUT/p1/uInitrd"
pf_populate_chmod 0644 "$OUT/p1/uInitrd"
cp -f "$BIN/fel-sdboot.sunxi" "$OUT/p1/pfboot/fel-sdboot.sunxi"
pf_populate_chmod 0644 "$OUT/p1/pfboot/fel-sdboot.sunxi"
cp -f "$BIN/u-boot-sunxi-with-spl.bin" "$OUT/p1/pfboot/u-boot-sunxi-with-spl.bin"
pf_populate_chmod 0644 "$OUT/p1/pfboot/u-boot-sunxi-with-spl.bin"
cp -f "$ROOT/image/boot/boot.cmd" "$OUT/p1/pfboot/boot.cmd"
pf_populate_chmod 0644 "$OUT/p1/pfboot/boot.cmd"
cp -f "$ROOT/image/boot/boot-emmc.cmd" "$OUT/p1/pfboot/boot-emmc.cmd"
pf_populate_chmod 0644 "$OUT/p1/pfboot/boot-emmc.cmd"
cp -f "$OUT/initramfs/pf1007-build" "$OUT/p1/BUILDINFO"
pf_populate_chmod 0644 "$OUT/p1/BUILDINFO"
# Release image-boot sets PF_REQUIRE_REAL_UBOOT_EMMC=1. Fixture packs
# leave it unset so a stub tree still reaches the later gates. When the
# flag is set, p1 gets VERSION, the eMMC U-Boot, and the raw 32-byte pin,
# and a pin mismatch fails closed.
case ${PF_REQUIRE_REAL_UBOOT_EMMC:-} in
    ''|0) ;;
    1)
        if [ -L "$BIN/u-boot-emmc.bin" ] || [ ! -f "$BIN/u-boot-emmc.bin" ]; then
            echo "missing $BIN/u-boot-emmc.bin" >&2
            exit 1
        fi
        if ! "$ROOT/image/uboot/check-boot0-pin.sh" "$BIN/u-boot-emmc.bin" \
            "$ROOT/image/uboot/boot0.sha256" "$OUT/p1/boot0.sha256"; then
            exit 1
        fi
        pf_populate_chmod 0644 "$OUT/p1/boot0.sha256"
        cp -f "$BIN/u-boot-emmc.bin" "$OUT/p1/u-boot-emmc.bin"
        pf_populate_chmod 0644 "$OUT/p1/u-boot-emmc.bin"
        printf '%s\n' "$PF_VERSION" > "$OUT/p1/VERSION"
        pf_populate_chmod 0644 "$OUT/p1/VERSION"
        ;;
    *)
        echo "PF_REQUIRE_REAL_UBOOT_EMMC must be unset, empty, 0, or 1" >&2
        exit 1
        ;;
esac
image_install_dev_firmware "$OUT"
pack_assert_links_after
(
    cd "$OUT/p1"
    find . -type f ! -name SHA256SUMS -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > SHA256SUMS
)
pf_populate_chmod 0644 "$OUT/p1/SHA256SUMS"
if ! image_assert_no_firmware "$BIN" 0; then
    pack_bin_gate_failed=1
    exit 1
fi
if [ "$OUT" != "$BIN" ]; then
    if ! image_assert_no_firmware "$OUT" 0; then
        exit 1
    fi
fi
if ! image_assert_no_firmware_list "$OUT/initramfs/list.txt"; then
    exit 1
fi
if [ -z "${PF_FIRMWARE_DIR:-}" ]; then
    # mutation-anchor: pack-boot-manifest-out
    if ! image_assert_release_manifest "$OUT"; then
        exit 1
    fi
    # mutation-anchor: pack-boot-manifest-out-end
    # mutation-anchor: pack-boot-uinitrd-out
    if ! image_assert_release_uinitrd "$OUT/uInitrd"; then
        exit 1
    fi
    # mutation-anchor: pack-boot-uinitrd-out-end
    if [ "$OUT" != "$BIN" ]; then
        # mutation-anchor: pack-boot-manifest-bin
        if ! image_assert_release_manifest "$BIN"; then
            pack_bin_gate_failed=1
            exit 1
        fi
        # mutation-anchor: pack-boot-manifest-bin-end
    fi
    # mutation-anchor: pack-boot-uinitrd-p1
    if ! image_assert_release_uinitrd "$OUT/p1/uInitrd"; then
        exit 1
    fi
    # mutation-anchor: pack-boot-uinitrd-p1-end
fi
pack_gates_ok=1
echo "image-boot p1 ready"
if [ "$PF_DEV_CONSOLE" = 1 ]; then
    image_dev_console_banner
fi
if [ -n "${PF_FIRMWARE_DIR:-}" ]; then
    image_firmware_banner
fi
