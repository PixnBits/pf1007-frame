# Kernel inputs

Linux 6.12.113, `sunxi_defconfig`, then `pf1007.config`, then `olddefconfig`.
The committed fragment is `CONFIG_TOUCHSCREEN_SILEAD=m`. `PF_SILEAD=y` rewrites
that to `=y` on a copy at build time.

`patches/series` is the jadard panel driver, the DTB makefile line,
`pf1007-mmc-rw-release.patch`, then four light and speaker patches.
`pf1007-lradc-light.patch` adds the IIO driver for the LRADC light channel.
`pf1007-sun8i-codec-analog-hp-diff.patch` adds two headphone controls for the
differential speaker wiring. `pf1007-simple-amplifier-order.patch` powers the
external amplifier on after the codec headphone driver and off before it.
`pf1007-speaker-defaults.patch` is last. On this board it writes the validated
speaker route from the codec probe, before DAPM reads the mixer bits. Other
boards omit the two DT properties and keep the previous register state.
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
fragment adds `CONFIG_PF1007_LRADC_LIGHT=y`, `CONFIG_SND_SIMPLE_CARD=y`, and
`CONFIG_SND_SOC_SIMPLE_AMPLIFIER=y`. `CONFIG_SND_SIMPLE_CARD` selects
`CONFIG_SND_SIMPLE_CARD_UTILS`, which is not written in the fragment. A built
`.config` therefore differs from that reference by exactly those four
symbols, plus the toolchain version and capability lines.

The DTB set is the blindAM include chain plus `pf1007-blind-common.dtsi`,
`pf1007-sensors-audio.dtsi`, `sun8i-a33-pf1007-installer-ro.dts`,
`sun8i-a33-pf1007-emmcE.dts`, and `sun8i-a33-pf1007-emmc.dts`.
`kbuild-patch.sh` copies the whole `dts/` directory into the kernel tree.
blindAM includes `pf1007-sensors-audio.dtsi`, which describes the light sensor
and the speaker amplifier. installer-ro and emmcE include blindAM, so they
inherit that description. The DTB names do not change. blindAM is the shipped
DTB name. installer-ro is copied to `p1`. emmcE is built.
`sun8i-a33-pf1007-emmc.dtb` is the name staged on `p1` and in the eMMC payload.
See `docs/SENSORS-AUDIO.md`.

## Interface contract

The kernel half of the speaker. A later app change adds the player. The
detail, including function names, is in `docs/SENSORS-AUDIO.md`.

1. `/dev/snd/pcmC0D0p` with the sound chain built in, and the LRADC light
   driver built in. `linux-AM.config` already has the sun8i codec, the
   analog codec, sun4i I2S, the ADDA PR regmap, the dmaengine PCM helpers,
   and `CONFIG_DMA_SUN6I` as `=y`. `pf1007.config` adds
   `CONFIG_PF1007_LRADC_LIGHT=y`, `CONFIG_SND_SIMPLE_CARD=y`, and
   `CONFIG_SND_SOC_SIMPLE_AMPLIFIER=y` (simple-card selects
   `CONFIG_SND_SIMPLE_CARD_UTILS`). `tests/check_image_kernel_config.sh`
   rejects `=m` for that whole list. The device node appears when the
   card binds.
2. Sound nodes are in `dts/pf1007-sensors-audio.dtsi`, included from
   blindAM. installer-ro and emmcE include blindAM.
3. PH9 is the `simple-audio-amplifier` enable GPIO. The driver requests
   it low and drives it only from the DRV DAPM event. Userspace does not.
4. Boot mixer, with no `amixer`. `&codec` has `pf1007,speaker-btl`.
   `&codec_analog` has `pf1007,speaker-btl-hp-volume = <32>`. The labels
   are `codec` in `sun8i-a33.dtsi` and `codec_analog` in
   `sun8i-a23-a33.dtsi` (the analog component's device). 32 is about
   -31 dB on the sun8i headphone TLV. It is the conservative level from
   the RAM-boot test. Q51, the final calibration, is still open. The
   player may still set the same controls by ioctl. The preset leaves
   every DAPM power bit and PH9 alone, so the amplifier stays off until
   a stream.

   | Control | Register | Value |
   | --- | --- | --- |
   | AIF1 Slot 0 Digital DAC Playback Switch | 0x130 bits 15 and 11 | 1, 1 |
   | AIF1 DA0 Playback Volume | 0x058 | 0xa0a0 (0 dB) |
   | DAC Playback Volume | 0x124 | 0xa0a0 (0 dB) |
   | Headphone Playback Volume | 0x00 bits [5:0] | 32 |
   | DAC Playback Switch | 0x01 and 0x02 bit 1 | 1, 0 |
   | Headphone Source Playback Route | 0x03 bits 0 and 1 | Mixer, DAC |
   | Headphone Playback Switch | 0x03 bits 2 and 3 | on, muted |
   | Left-to-Right / Right-to-Left negative | 0x07 bits 1 and 0 | on, off |

5. The dev-console hook is diagnostic only (`tools/dev/pf1007-snd`,
   `pf-hw-test diag`). It is packed only for `PF_DEV_CONSOLE=1`.

`soc_probe_component()` runs `.probe` before `snd_soc_dapm_add_routes()`,
and the analog driver adds its own routes inside `.probe`, so both writes
happen before `dapm_set_mixer_path_status()` and `dapm_connect_mux()` read
the bits. The analog PR regmap has no cache. The digital flat cache is
what DAPM reads. No driver in this chain sets `use_pmdown_time`, so
`snd_soc_runtime_ignore_pmdown_time()` is true and
`snd_soc_dapm_stream_stop()` powers down at once. The five-second
power-down hypothesis does not apply here. Power-down is already
amplifier, then headphone driver, then DAC. Power-up was amplifier first;
the `subseq` patch runs the headphone driver's 700 ms startup before PH9
goes high. Anything that still crackles is Nick's decision. The diag run
(clean tones, one hard-stop, three seconds of silence) is how Frame
separates a file cut from a codec click.
