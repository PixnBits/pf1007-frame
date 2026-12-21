#!/bin/sh
# Patch and build U-Boot v2025.10 pf1007l_backup_defconfig. SPL must end <= 0x5e00.
set -eu
cd /src
umask 022
export PYTHONDONTWRITEBYTECODE=1
src=/src/out/src/u-boot
[ -d "$src" ]

apply_one() {
    pf=$1
    log=$(patch -d "$src" -p1 --dry-run -F0 --forward -i "$pf" 2>&1) || {
        printf '%s\n' "$log" >&2
        echo "patch dry-run failed: $pf" >&2
        exit 1
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        echo "patch needs fuzz or offset: $pf" >&2
        exit 1
    fi
    patch -d "$src" -p1 -F0 --forward -i "$pf" >/dev/null
    echo "patch ok $pf"
}

if [ ! -f "$src/configs/pf1007l_backup_defconfig" ]; then
    apply_one /src/image/uboot/pf1007l-uboot.patch
    apply_one /src/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch
fi
[ -f "$src/configs/pf1007l_backup_defconfig" ]
python3 /src/image/uboot/check-spl-mmc2-legacy.py \
    --patch /src/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch \
    --source "$src/drivers/mmc/sunxi_mmc.c"

export ARCH=arm
export CROSS_COMPILE=arm-linux-gnueabihf-
KCFLAGS="-ffile-prefix-map=/src=. -fdebug-prefix-map=/src=. -frandom-seed=pf1007 -fno-record-gcc-switches"
export KCFLAGS
O=/src/out/build/uboot
mkdir -p "$O" /src/out/image
make -C "$src" O="$O" pf1007l_backup_defconfig
# SD env location. This O dir only; the eMMC build below does not merge it.
"$src/scripts/kconfig/merge_config.sh" -m -O "$O" \
    "$O/.config" /src/image/uboot/sd.config
make -C "$src" O="$O" olddefconfig
for _sym in \
    CONFIG_ENV_IS_IN_FAT=y \
    'CONFIG_ENV_FAT_INTERFACE="mmc"' \
    'CONFIG_ENV_FAT_DEVICE_AND_PART=":4"' \
    'CONFIG_ENV_FAT_FILE="uboot.env"' \
    CONFIG_ENV_SIZE=0x10000 \
    CONFIG_ENV_WRITEABLE_LIST=y \
    CONFIG_ENV_APPEND=y
do
    if ! grep -qx "$_sym" "$O/.config"; then
        echo "sd uboot .config missing $_sym" >&2
        exit 1
    fi
done
if grep -qx 'CONFIG_ENV_FAT_DEVICE_AND_PART=":auto"' "$O/.config"; then
    echo "sd uboot .config still has :auto" >&2
    exit 1
fi
python3 /src/image/uboot/check-spl-mmc2-legacy.py --config "$O/.config"
for _sym in CONFIG_CMD_HASH=y CONFIG_SHA256=y CONFIG_HASH_VERIFY=y CONFIG_CMD_MEMORY=y; do
    if ! grep -qx "$_sym" "$O/.config"; then
        echo "uboot .config missing $_sym" >&2
        exit 1
    fi
done
# SD flags header only. The eMMC make below uses its own header.
SD_KCFLAGS="$KCFLAGS -include /src/image/uboot/sd-env-flags.h"
make -C "$src" O="$O" -j"$(nproc)" KCFLAGS="$SD_KCFLAGS"
cp -f "$O/u-boot-sunxi-with-spl.bin" /src/out/image/u-boot-sunxi-with-spl.bin
python3 /src/image/uboot/check-emmc-spl.py /src/out/image/u-boot-sunxi-with-spl.bin
python3 - << 'PY'
import pathlib, sys
p = pathlib.Path("/src/out/image/u-boot-sunxi-with-spl.bin").read_bytes()
window = p[:0x6000]
end = max(i for i, b in enumerate(window) if b) + 1
print("SPL code ends at %#x (limit 0x5e00)" % end)
if end > 0x5e00:
    sys.exit("SPL is too close to the stack/global-data area")
if 8192 + len(p) >= 1024 * 1024:
    sys.exit("u-boot-sunxi-with-spl.bin reaches the first partition")
print("u-boot-sunxi-with-spl.bin bytes %d" % len(p))
PY
# Text form of the compiled-in SD default env. Packed into p4 as uboot.env
# so the file is measurable and first boot is not an empty env.
# bootcmd is this compiled-in text (run distro_bootcmd). A stored copy
# in the FAT file is not the source: WRITEABLE_LIST rejects it on import
# and ENV_APPEND keeps this default.
make -C "$src" O="$O" u-boot-initial-env
cp -f "$O/u-boot-initial-env" /src/out/image/sd-uboot-initial-env
if ! grep -qx "bootcmd=run distro_bootcmd" /src/out/image/sd-uboot-initial-env; then
    echo "sd u-boot-initial-env missing bootcmd=run distro_bootcmd" >&2
    exit 1
fi
if grep -q "bootcmd=setenv devtype mmc" /src/out/image/sd-uboot-initial-env; then
    echo "sd u-boot-initial-env looks like the eMMC bootcmd" >&2
    exit 1
fi

# Second build: same patched tree, separate O dir, eMMC fragment.
# Epoch is a committed integer so u-boot-emmc.bin does not follow PF_BUILD_SHA.
_emmc_epoch=$(tr -d ' \n\t\r' < /src/image/uboot/emmc-epoch.txt)
case $_emmc_epoch in
    ''|*[!0-9]*)
        echo "emmc-epoch.txt must be a decimal integer" >&2
        exit 1
        ;;
esac
SOURCE_DATE_EPOCH=$_emmc_epoch
KBUILD_BUILD_TIMESTAMP=$(date -u -d "@$_emmc_epoch" '+%Y-%m-%d %H:%M:%S')
export SOURCE_DATE_EPOCH KBUILD_BUILD_TIMESTAMP
# CFG_ENV_FLAGS_LIST_STATIC for this variant is -include'd only here.
# The SD objects above keep the caller SOURCE_DATE_EPOCH and use the
# SD flags header, not this one.
EMMC_KCFLAGS="$KCFLAGS -include /src/image/uboot/emmc-env-flags.h"
O_EMMC=/src/out/build/uboot-emmc
mkdir -p "$O_EMMC"
make -C "$src" O="$O_EMMC" pf1007l_backup_defconfig
"$src/scripts/kconfig/merge_config.sh" -m -O "$O_EMMC" \
    "$O_EMMC/.config" /src/image/uboot/emmc.config
make -C "$src" O="$O_EMMC" olddefconfig
/src/image/uboot/check-emmc-config.sh "$O_EMMC/.config"
python3 /src/image/uboot/check-spl-mmc2-legacy.py --config "$O_EMMC/.config"
make -C "$src" O="$O_EMMC" -j"$(nproc)" KCFLAGS="$EMMC_KCFLAGS"
make -C "$src" O="$O_EMMC" u-boot-initial-env
/src/image/uboot/check-emmc-env.sh "$O_EMMC/u-boot-initial-env"
echo "eMMC default env bootcmd:"
grep '^bootcmd=' "$O_EMMC/u-boot-initial-env"
echo "eMMC default env scriptaddr:"
grep '^scriptaddr=' "$O_EMMC/u-boot-initial-env" || true
echo "eMMC default env boot_targets:"
grep '^boot_targets=' "$O_EMMC/u-boot-initial-env" || true
cp -f "$O_EMMC/u-boot-sunxi-with-spl.bin" /src/out/image/u-boot-emmc.bin
python3 /src/image/uboot/check-emmc-spl.py /src/out/image/u-boot-emmc.bin
_emmc_hash=$(sha256sum /src/out/image/u-boot-emmc.bin | awk '{ print $1 }')
if [ "${PF_BOOT0_REPIN:-}" = 1 ]; then
    echo "boot0 pin: new hash ${_emmc_hash}"
    echo "boot0 pin: write image/uboot/boot0.sha256 after review (see image/uboot/BOOT0-PIN.md)"
    exit 1
fi
if ! /src/image/uboot/check-boot0-pin.sh \
    /src/out/image/u-boot-emmc.bin /src/image/uboot/boot0.sha256; then
    echo "boot0 pin: set PF_BOOT0_REPIN=1 to print a new hash without writing the pin" >&2
    exit 1
fi
echo "image-uboot output ready"
