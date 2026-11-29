# eMMC U-Boot build

## Goal
`make image-uboot` produces `out/image/u-boot-emmc.bin` from `pf1007l_backup_defconfig` + `image/uboot/emmc.config`, with a `.config` check before compile and an SPL/image size check after. `make image-initramfs` and `make image-gen` reject a non-eGON fixture at the file `gen.sh` pins. Mutation tests live under `tests/uboot/` and `make test`.

## Wrong if
The SD `u-boot-sunxi-with-spl.bin` bytes change. Env is FAT (or anywhere but MMC user-area 0xF0000/0xF8000). `CONFIG_BOOTCOUNT_LIMIT=y`. `CONFIG_ENV_MMC_DEVICE_INDEX` is 0. Hardware boot0 / installer write paths are armed. `tests/fw/*` that call `gen.sh` directly break. The real-U-Boot guard checks a different file than the one `gen.sh` pins. The fixture-leak test requires a previous `image-uboot` output or reads or writes the repository `out/`.

## Decisions
- `CONFIG_ENV_MMC_DEVICE_INDEX=1` (eMMC = U-Boot mmc 1 = Linux mmcblk2). `board/sunxi/board.c` `mmc_get_env_dev()` returns 1 on `BOOT_DEVICE_MMC2`; the index is the FEL/RAM fallback.
- Disable `ENV_IS_IN_FAT` (and EXT4/NOWHERE/UBI). `env_get_location()` on MMC boot returns FAT at prio 0 before MMC when `ENV_IS_IN_FAT` is on (`board/sunxi/board.c:152-155`).
- Do not set `SYS_MMCSD_RAW_MODE_U_BOOT_SECTOR=0x50`. Sunxi user-area load is `0x40 + DATA_PART_OFFSET 0x10 = 0x50` (`spl_mmc.c:407-409`). Setting 0x50 would load 0x60.
- SPL SRAM check uses the eGON length window (BROM load size), not the 0xff binman pad to 0x8000.
- Fixture leak guard is inside `gen.sh`, after it resolves `u-boot-emmc.bin` (`$OUT` first, then the host image dir) and before `image_ship_boot0_pin`. `image-initramfs` and `image-gen` pass `PF_REQUIRE_REAL_UBOOT_EMMC=1` on that `gen.sh` command. Unset, empty, and `0` leave the text fixture for direct `gen.sh` callers. Any other value fails closed. Checking `$(CURDIR)/out/image/u-boot-emmc.bin` from the Makefile is the wrong file when `PF_GEN_OUT` is a sibling output directory.
- The OUT-first case in `tests/uboot/test_emmc_fixture_leak.sh` runs `gen.sh` from a `make_script_root` temp tree. A synthetic valid image is at `<fake>/out/image/u-boot-emmc.bin` and the text fixture is at `<fake>/out/image-devconsole/u-boot-emmc.bin`. `PF_GEN_OUT` is that devconsole directory and `PF_REQUIRE_REAL_UBOOT_EMMC=1`. The case must fail with `boot0 pin: u-boot-emmc.bin is not a real eMMC U-Boot` and must not write `boot0.sha256` there. It does not read or write the repository `out/`.

## Units
- U1 fragment + check scripts
- U2 ubuild inner/outer + initramfs recipe
- U3 tests + defconfig drift
- U4 docs
