#!/bin/sh
# aic8800_bsp then aic8800_fdrv. Runs only inside the pinned image.
set -eu
cd /src
umask 022
export ARCH=arm
export CROSS_COMPILE=arm-linux-gnueabihf-
export LOCALVERSION=
export KBUILD_BUILD_USER=pf1007
export KBUILD_BUILD_HOST=pf1007
export KBUILD_BUILD_VERSION=1
export USER=pf1007
export LOGNAME=pf1007
MOD=/src/out/build/aic8800
KSRC=/src/out/src/linux
O=/src/out/build/linux
[ -d "$MOD/aic8800_bsp" ]
[ -d "$MOD/aic8800_fdrv" ]
[ -d "$KSRC/arch/arm" ]
[ -f "$O/include/config/kernel.release" ]
# image-kernel builds vmlinux (zImage) and writes vmlinux.symvers.
# External modpost reads Module.symvers. MODVERSIONS is off, so the two
# dumps are the same export list. Do not overwrite a file a modules build left.
if [ ! -s "$O/Module.symvers" ]; then
    [ -s "$O/vmlinux.symvers" ]
    cp -f "$O/vmlinux.symvers" "$O/Module.symvers"
fi
# GCC keeps the last matching prefix map. Put /src first and the longer
# directories after it. The kernel tree is out/src/linux, so a lone /src map
# leaves "./out/src/linux/..." in __FILE__.
pm() {
    printf '%s' \
        "-ffile-prefix-map=$1=$2 -fdebug-prefix-map=$1=$2 -fmacro-prefix-map=$1=$2 "
}
KCFLAGS="$(pm /src .) $(pm "$O" kbuild) $(pm "$KSRC" linux) $(pm "$MOD" aic8800)-frandom-seed=pf1007 -fno-record-gcc-switches"
export KCFLAGS
make -C "$KSRC" O="$O" M="$MOD/aic8800_bsp" ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- \
    KCFLAGS="$KCFLAGS" -j"$(nproc)" modules
sym=$MOD/aic8800_bsp/Module.symvers
[ -f "$sym" ]
make -C "$KSRC" O="$O" M="$MOD/aic8800_fdrv" ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- \
    KBUILD_EXTRA_SYMBOLS="$sym" KCFLAGS="$KCFLAGS" -j"$(nproc)" modules
mkdir -p /src/out/image/modules
for name in aic8800_bsp aic8800_fdrv; do
    ko=$MOD/$name/$name.ko
    [ -f "$ko" ]
    arm-linux-gnueabihf-strip --strip-debug "$ko"
    cp -f "$ko" "/src/out/image/modules/$name.ko"
done
echo "wifi modules ready"
