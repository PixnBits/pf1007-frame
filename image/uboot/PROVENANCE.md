# U-Boot inputs

Base is U-Boot v2025.10, commit e50b1e8715011def8aff1588081a2649a2c6cd47.
`image/sources.lock` pins the commit archive from source.denx.de for that
commit, which is the v2025.10 tag commit. The build checks the sha256 pin.
Upstream signature notes are in `image/SIGNATURES.md`.

The patches came from a third-party tree and were reviewed as data. Apply them
in this order:

1. `pf1007l-uboot.patch`
2. `pf1007l-v2025.10-no-mmc-hs.patch`

They add `configs/pf1007l_backup_defconfig` and
`arch/arm/dts/sun8i-a33-pf1007l-backup.dts`, then set the eMMC to 4-bit, 26
MHz, without HS. The same limit applies in the SPL legacy path
(`sunxi_mmc_init` for controller 2): `CONFIG_SPL_DM` is off, so the DM
probe and the dts `bus-width` / `max-frequency` / `pf1007l,no-mmc-hs`
properties are not used there. SD MMC0 keeps the upstream 52 MHz HS
setting.

The build target is `pf1007l_backup_defconfig`. The SPL image must end at or
before `0x5e00`. A binary built earlier with a different toolchain has sha256
`fb6bfff13f0cd4257716a9dc6dd1041192eda9ac998b7b080639a8d60be76d26`. This tree's
toolchain is the pinned bookworm cross compiler, so the hash differs.

`make image-uboot` also builds an eMMC variant from the same patched tree
into `out/build/uboot-emmc`. After `pf1007l_backup_defconfig` it merges
`image/uboot/emmc.config` (`scripts/kconfig/merge_config.sh -m`, then
`olddefconfig`). `image/uboot/check-emmc-config.sh` runs on that `.config`
before compile. The built-in `bootcmd` is the single line in
`image/uboot/emmc-bootcmd.txt` (load and source only `mmc 1:1 /boot.scr`).
After compile, `image/uboot/check-emmc-env.sh` checks `u-boot-initial-env`.
The output is `out/image/u-boot-emmc.bin`.

The SD build uses the same defconfig in `out/build/uboot`, then merges
`image/uboot/sd.config` (`merge_config.sh -m`, then `olddefconfig`).
That fragment sets `CONFIG_ENV_FAT_DEVICE_AND_PART=":4"`,
`CONFIG_ENV_WRITEABLE_LIST=y`, and `CONFIG_ENV_APPEND=y`. `ENV_APPEND`
is also selected by `ENV_WRITEABLE_LIST`. `image/ubuild-inner.sh`
asserts both after `olddefconfig`. The fragment is not merged into
`out/build/uboot-emmc`.

The SD compile passes `KCFLAGS -include image/uboot/sd-env-flags.h`.
`CFG_ENV_FLAGS_LIST_STATIC` there is `pf_emmc_boot0:sw` (string,
writeable). That is the only listed name. `image/boot/boot.cmd` reads
`${pf_emmc_boot0}` and, after the one-shot succeeds, deletes the name
and runs `saveenv`. The Linux writer stores that name in `uboot.env`
with value 1. FAT import is `H_EXTERNAL` (`env/fat.c`), so the name has
to be writeable or the request is dropped.

These names are not on the SD list. `bootcmd`, `preboot`, `bootargs`,
and `boot_targets` are boot policy. The compiled-in default is
`bootcmd=run distro_bootcmd`, and `boot.cmd` sets `bootargs` in RAM on
every boot. `ENV_APPEND` keeps that default when an unlisted stored
name is rejected. `bootlimit`, `altbootcmd`, and `pf_try` are eMMC
trial-boot names. `boot.cmd` does not read or save them.
`pf_emmc_boot0_pad`, `pf_emmc_boot0_expect`, `pf_emmc_boot0_bytes`,
`pf_emmc_boot0_over`, and `pf_emmc_boot0_blocks` are `setexpr` scratch
in `boot.cmd`, recomputed in RAM. The block count rounds up.
`pf_emmc_boot0_mod` is not set. `pf_emmc_boot0_request` is a shell function in
`image/installer/lib/emmc-write.sh`, not a U-Boot environment name.
`boot_slot`, `bootcount`, `upgrade_available`, and `rollback` stay on
the eMMC list. The SD FAT file is not that store.

`uboot.env` is still packed from the SD `u-boot-initial-env` text so
the file is measurable and first boot is not an empty environment. The
packed file is not the source of `bootcmd`.

The eMMC make uses a committed `SOURCE_DATE_EPOCH` from
`image/uboot/emmc-epoch.txt` (1759708800, 2025-10-06T00:00:00Z, the
v2025.10 release day) so `u-boot-emmc.bin` does not follow `PF_BUILD_SHA`.
The SD make keeps the epoch from `image/common.sh`. The eMMC make
passes `KCFLAGS -include image/uboot/emmc-env-flags.h` and does not use
the SD header. `CONFIG_ENV_WRITEABLE_LIST=y` in `emmc.config` applies
to that variant only. Network boot commands are off in the same
fragment. After the eMMC binary is built, its sha256
must equal `image/uboot/boot0.sha256` (64 lowercase hex digits plus a
newline). `PF_BOOT0_REPIN=1` prints a new hash and exits without writing
that file. See `image/uboot/BOOT0-PIN.md`.
`image/uboot/check-emmc-spl.py` checks the eGON magic and checksum (stamp
`0x5F0A6C39`), the length (at least `0x200`, a multiple of `0x2000`, and
no larger than the file), the `0xff` pad from that length through
`0x8000`, the SRAM SPL limit `0x5e00`, U-Boot proper at `0x8000`, and
that `0x2000` plus the file size stays at or before the env at `0xF0000`.
It runs on the eMMC binary and on the SD binary
`out/image/u-boot-sunxi-with-spl.bin`.
