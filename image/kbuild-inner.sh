#!/bin/sh
# sunxi_defconfig + fragment + olddefconfig, then zImage, DTBs, and a
# module-prepare tree. Runs only inside the pinned image.
set -eu
cd /src
umask 022
frag=/src/out/build/pf1007.fragment
[ -f "$frag" ]
[ -d /src/out/src/linux/arch/arm ]
export ARCH=arm
export CROSS_COMPILE=arm-linux-gnueabihf-
export LOCALVERSION=
export KBUILD_BUILD_USER=pf1007
export KBUILD_BUILD_HOST=pf1007
export KBUILD_BUILD_VERSION=1
export USER=pf1007
export LOGNAME=pf1007
KCFLAGS="-ffile-prefix-map=/src=. -fdebug-prefix-map=/src=. -fmacro-prefix-map=/src=. -frandom-seed=pf1007 -fno-record-gcc-switches"
export KCFLAGS
KSRC=/src/out/src/linux
O=/src/out/build/linux
mkdir -p "$O" /src/out/image
make -C "$KSRC" O="$O" sunxi_defconfig
sh "$KSRC/scripts/kconfig/merge_config.sh" -m -O "$O" "$O/.config" "$frag"
make -C "$KSRC" O="$O" olddefconfig
PF_CHECK_BUILT_CONFIG=1 sh /src/tests/check_image_kernel_config.sh
make -C "$KSRC" O="$O" -j"$(nproc)" KCFLAGS="$KCFLAGS" \
    zImage dtbs modules_prepare
# zImage pulls this host tool in via CONFIG_BLK_DEV_INITRD. Build it directly
# if that dependency did not leave the binary the initramfs pack expects.
if [ ! -x "$O/usr/gen_init_cpio" ]; then
    mkdir -p "$O/usr"
    gcc -O2 -o "$O/usr/gen_init_cpio" "$KSRC/usr/gen_init_cpio.c"
fi
cp -f "$O/arch/arm/boot/zImage" /src/out/image/zImage
cp -f "$O/arch/arm/boot/dts/allwinner/sun8i-a33-pf1007-blindAM.dtb" /src/out/image/
cp -f "$O/arch/arm/boot/dts/allwinner/sun8i-a33-pf1007-installer-ro.dtb" /src/out/image/
cp -f "$O/arch/arm/boot/dts/allwinner/sun8i-a33-pf1007-emmcE.dtb" /src/out/image/
cp -f "$O/arch/arm/boot/dts/allwinner/sun8i-a33-pf1007-emmc.dtb" /src/out/image/
PF_SILEAD=${PF_SILEAD:-m}
if [ "$PF_SILEAD" = m ]; then
    make -C "$KSRC" O="$O" -j"$(nproc)" KCFLAGS="$KCFLAGS" \
        drivers/input/touchscreen/silead.ko
    mkdir -p /src/out/image/modules
    cp -f "$O/drivers/input/touchscreen/silead.ko" /src/out/image/modules/silead.ko
fi
ln -sfn ../../src/linux "$O/source"
test -x "$O/usr/gen_init_cpio"
echo "kernel outputs ready"
