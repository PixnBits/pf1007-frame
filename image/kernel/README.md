# Kernel inputs

Linux 6.12.113, `sunxi_defconfig`, then `pf1007.config`, then `olddefconfig`.
The committed fragment is `CONFIG_TOUCHSCREEN_SILEAD=m`. `PF_SILEAD=y` rewrites
that to `=y` on a copy at build time.

`patches/series` is the jadard panel driver, the DTB makefile line,
`pf1007-mmc-rw-release.patch`, then `pf1007-lradc-light.patch`.
`pf1007-lradc-light.patch` adds the IIO driver for the LRADC light channel.
`sun6i_mipi_dsi.c` in the shipped tree is byte-identical to Linux 6.12.113, so
no sun6i patch is applied. `sunxi-mmc-no-ddr.patch` and
`pf1007-mmc-readonly.patch` are applied, then `patches/series`.
`pf1007-mmc-rw-release.patch` is in that series. The read-only patch is gated
on the host DT property `pf1007,force-ro`. The release patch can open one
card's main user area for the rest of one installer boot. The flag is per
card, on that card's `mmc_blk_data`, not a module-global flag.
`kbuild-patch.sh` copies `pf1007_rw_release.h` into `drivers/mmc/core/` before
the series.

`linux-AM.config` is the old shipped `.config` used as the reference. The
fragment adds `CONFIG_PF1007_LRADC_LIGHT=y`. A built `.config` differs from
that reference by that symbol, plus the toolchain version and capability
lines. `tests/check_image_kernel_config.sh` requires the symbol to be `=y`.

The DTB set is the blindAM include chain plus `pf1007-blind-common.dtsi`,
`pf1007-lradc-light.dtsi`, `sun8i-a33-pf1007-installer-ro.dts`,
`sun8i-a33-pf1007-emmcE.dts`, and `sun8i-a33-pf1007-emmc.dts`.
`kbuild-patch.sh` copies the whole `dts/` directory into the kernel tree.
blindAM includes `pf1007-lradc-light.dtsi`, which enables the LRADC light
sensor. installer-ro and emmcE include blindAM, so they inherit that
description. The DTB names do not change. blindAM is the shipped DTB name.
installer-ro is copied to `p1`. emmcE is built.
`sun8i-a33-pf1007-emmc.dtb` is the name staged on `p1` and in the eMMC payload.
See `docs/LIGHT-SENSOR.md`.

## Light sensor

The IIO device name is `pf1007-lradc-light`. The channel is `in_voltage0_raw`,
an integer from 0 to 63. The driver is built in (`CONFIG_PF1007_LRADC_LIGHT=y`).
Dev-console images pack `/usr/bin/pf-hw-test` (`light` and `light-watch`) only
when `PF_DEV_CONSOLE=1`. `list.txt.in` does not name that tool.
