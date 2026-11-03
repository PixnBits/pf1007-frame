#!/bin/sh
# FEL stub. The raw binary must match the sunxi-tools v1.4.2 build.
# Debian mkimage -T sunxi_egon is tried first. If its hash differs, U-Boot's
# tools/mkimage is built from the extracted v2025.10 tree.
set -eu
cd /src
umask 022
mkdir -p /src/out/build/fel /src/out/image
C=arm-linux-gnueabihf-
"$C"gcc -march=armv5te -mfloat-abi=soft -g -Os -marm -fpic -Wall \
    -fno-common -fno-builtin -ffreestanding -nostdlib -mno-thumb-interwork \
    -fno-stack-protector \
    -ffile-prefix-map=/src=. -fdebug-prefix-map=/src=. \
    -o /src/out/build/fel/fel-sdboot.elf \
    -T /src/image/felstub/fel-sdboot.lds -Wl,-N \
    /src/image/felstub/fel-sdboot.S
"$C"objcopy -O binary /src/out/build/fel/fel-sdboot.elf /src/out/build/fel/fel-sdboot.bin
WANT_BIN=3d1654075a8888eafd51c9d699cb7e37deea293ad91063175d01ae1d1b78a27b
WANT_SUNXI=14214923b9c18481317006268301f45c7873e35d6883be7de2760b14ebd32768
got=$(sha256sum /src/out/build/fel/fel-sdboot.bin | awk '{print $1}')
echo "fel-sdboot.bin $got"
if [ "$got" != "$WANT_BIN" ]; then
    echo "fel-sdboot.bin hash mismatch" >&2
    echo "want $WANT_BIN" >&2
    exit 1
fi
mkimage -T sunxi_egon -d /src/out/build/fel/fel-sdboot.bin \
    /src/out/build/fel/fel-sdboot.debian.sunxi >/dev/null
got=$(sha256sum /src/out/build/fel/fel-sdboot.debian.sunxi | awk '{print $1}')
echo "debian mkimage fel-sdboot.sunxi $got"
if [ "$got" = "$WANT_SUNXI" ]; then
    cp -f /src/out/build/fel/fel-sdboot.debian.sunxi /src/out/image/fel-sdboot.sunxi
    echo "fel stub matches today's sunxi image"
    exit 0
fi
echo "debian mkimage hash differs; building U-Boot tools/mkimage"
if [ ! -d /src/out/src/u-boot/tools ]; then
    echo "u-boot source is not extracted" >&2
    exit 1
fi
O=/src/out/build/uboot-tools
mkdir -p "$O"
make -C /src/out/src/u-boot O="$O" tools-only_defconfig
sed -i 's/^CONFIG_TOOLS_MKEFICAPSULE=y/# CONFIG_TOOLS_MKEFICAPSULE is not set/' "$O/.config"
make -C /src/out/src/u-boot O="$O" olddefconfig
make -C /src/out/src/u-boot O="$O" -j"$(nproc)" tools-only
"$O/tools/mkimage" -T sunxi_egon -d /src/out/build/fel/fel-sdboot.bin \
    /src/out/build/fel/fel-sdboot.sunxi >/dev/null
got=$(sha256sum /src/out/build/fel/fel-sdboot.sunxi | awk '{print $1}')
echo "uboot mkimage fel-sdboot.sunxi $got"
cp -f /src/out/build/fel/fel-sdboot.sunxi /src/out/image/fel-sdboot.sunxi
if [ "$got" != "$WANT_SUNXI" ]; then
    echo "fel-sdboot.sunxi hash differs from today's build" >&2
    echo "want $WANT_SUNXI" >&2
    echo "got  $got" >&2
    exit 1
fi
echo "fel stub matches today's sunxi image"
