# Kernel inputs

Linux 6.12.113, `sunxi_defconfig`, then `pf1007.config`, then `olddefconfig`.
`PF_SILEAD=m` rewrites `CONFIG_TOUCHSCREEN_SILEAD` on a copy of the fragment.
The committed fragment stays `=y`.

`patches/series` is the jadard panel driver and the DTB makefile line.
`sun6i_mipi_dsi.c` in the shipped tree is byte-identical to Linux 6.12.113, so
no sun6i patch is applied. `sunxi-mmc-no-ddr.patch` and
`pf1007-mmc-readonly.patch` are dry-run against the vanilla tree and are not
applied. The read-only patch returns before later declarations; #63/#64 rework
it. `linux-AM.config` is the shipped `.config` used as the reference.
Toolchain version and capability lines are the expected difference.

The DTB set is the blindAM include chain plus `pf1007-blind-common.dtsi` and
`sun8i-a33-pf1007-emmcE.dts`. emmcE is built and is not copied to `p1`.
