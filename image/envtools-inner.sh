#!/bin/sh
# Cross-build tools/env/fw_printenv only. mkimage is not built.
# tools-only_defconfig is the sandbox tools config. fw_printenv still reads
# /etc/fw_env.config at run time (tools/env/fw_env_private.h).
set -eu
cd /src
umask 022
src=/src/out/src/u-boot-env
[ -d "$src/tools/env" ]
[ -f "$src/configs/tools-only_defconfig" ]

export ARCH=sandbox
export CROSS_COMPILE=arm-linux-gnueabihf-
# scripts_basic must keep the native compiler. tools/env overrides HOSTCC to CC,
# and CC is $(CROSS_COMPILE)gcc, so fw_printenv is the ARM binary.
HOSTCFLAGS="-ffile-prefix-map=/src=. -fdebug-prefix-map=/src=. -frandom-seed=pf1007 -fno-record-gcc-switches"
export HOSTCFLAGS
export KCFLAGS="$HOSTCFLAGS"
export HOSTLDFLAGS="-static -Wl,--build-id=none"

O=/src/out/build/u-boot-env
mkdir -p "$O" /src/out/image
make -C "$src" O="$O" tools-only_defconfig
# KWBIMAGE selects TOOLS_LIBCRYPTO. Disable it or olddefconfig turns libcrypto back on.
bash "$src/scripts/config" --file "$O/.config" --disable TOOLS_KWBIMAGE
bash "$src/scripts/config" --file "$O/.config" --disable TOOLS_MKEFICAPSULE
bash "$src/scripts/config" --file "$O/.config" --disable TOOLS_LIBCRYPTO
make -C "$src" O="$O" olddefconfig
if grep -q '^CONFIG_TOOLS_LIBCRYPTO=y$' "$O/.config"; then
    echo "envtools still enables CONFIG_TOOLS_LIBCRYPTO; pinned toolchain has no libssl for this link" >&2
    exit 1
fi
make -C "$src" O="$O" envtools

bin=$O/tools/env/fw_printenv
if [ ! -f "$bin" ]; then
    echo "missing $bin" >&2
    exit 1
fi
# tools/env strips with $(STRIP). Strip again so the shipped file is stripped
# even if that rule used the wrong strip.
arm-linux-gnueabihf-strip --strip-unneeded "$bin"
hdr=$(arm-linux-gnueabihf-readelf -h "$bin")
printf '%s\n' "$hdr" | grep -q 'ELF32'
printf '%s\n' "$hdr" | grep -q 'Machine:.*ARM'
dyn=$(arm-linux-gnueabihf-readelf -d "$bin" 2>&1 || true)
if printf '%s\n' "$dyn" | grep -q 'NEEDED'; then
    echo "fw_printenv is not a static ELF (NEEDED present)" >&2
    printf '%s\n' "$dyn" >&2
    exit 1
fi
cp -f "$bin" /src/out/image/fw_printenv
chmod 755 /src/out/image/fw_printenv
echo "image-envtools output ready"
