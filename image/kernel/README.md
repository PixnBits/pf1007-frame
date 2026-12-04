# Kernel inputs

Linux 6.12.113, `sunxi_defconfig`, then `pf1007.config`, then `olddefconfig`.
The committed fragment is `CONFIG_TOUCHSCREEN_SILEAD=m`. `PF_SILEAD=y` rewrites
that to `=y` on a copy at build time.

`patches/series` is the jadard panel driver and the DTB makefile line.
`sun6i_mipi_dsi.c` in the shipped tree is byte-identical to Linux 6.12.113, so
no sun6i patch is applied. `sunxi-mmc-no-ddr.patch` and
`pf1007-mmc-readonly.patch` are applied, then `patches/series`.
`pf1007-mmc-rw-release.patch` is in that series. The read-only patch is gated
on the host DT property `pf1007,force-ro`. The release patch can open one
card's main user area for the rest of one installer boot. The flag is per
card, on that card's `mmc_blk_data`, not a module-global flag. `kbuild-patch.sh` copies
`pf1007_rw_release.h` into `drivers/mmc/core/` before the series. `linux-AM.config` is the shipped `.config`
used as the reference. Toolchain version and capability lines are the expected
difference.

The DTB set is the blindAM include chain plus `pf1007-blind-common.dtsi`,
`sun8i-a33-pf1007-installer-ro.dts`, `sun8i-a33-pf1007-emmcE.dts`, and
`sun8i-a33-pf1007-emmc.dts`. installer-ro is copied to `p1`. emmcE is
built. `sun8i-a33-pf1007-emmc.dtb` is the name staged on `p1` and in the
eMMC payload.
