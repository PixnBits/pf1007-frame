# Light sensor and speaker

The image kernel describes the LRADC ambient-light channel and the mono
speaker, and it presets the validated speaker mixer at boot. The behaviour
below comes from a RAM boot of this codec on the frame on 2026-10-30, with
Nick present, and from the Linux 6.12.113 sources. This note records that.
It does not decide whether any remaining crackle is acceptable for v1.
That is Nick's decision.

## Interface contract

The kernel side of the sound player. A later app change adds the player
on top of this. Each point is how this tree meets it.

1. `/dev/snd/pcmC0D0p` exists, the sound drivers are built in (`=y`), and
   the LRADC light driver is built in. `linux-AM.config` already builds
   `CONFIG_SND`, `CONFIG_SND_SOC`, `CONFIG_SND_SUN8I_CODEC`,
   `CONFIG_SND_SUN8I_CODEC_ANALOG`, `CONFIG_SND_SUN4I_I2S`,
   `CONFIG_SND_SUN8I_ADDA_PR_REGMAP`, `CONFIG_SND_DMAENGINE_PCM`,
   `CONFIG_SND_SOC_GENERIC_DMAENGINE_PCM`, and `CONFIG_DMA_SUN6I` as `=y`.
   `image/kernel/pf1007.config` lines 92, 100, and 101 add
   `CONFIG_PF1007_LRADC_LIGHT=y`, `CONFIG_SND_SIMPLE_CARD=y`, and
   `CONFIG_SND_SOC_SIMPLE_AMPLIFIER=y`. Simple-card selects
   `CONFIG_SND_SIMPLE_CARD_UTILS`. `tests/check_image_kernel_config.sh`
   (`FRAG_Y` around line 32, `BUILTIN_Y` around line 67) requires each of
   those symbols to be exactly `=y`. A built `.config` that has any of
   them as `=m` fails. OSS is not part of the chain. The PCM node itself
   appears when the card binds. That last step needs a boot to see.

2. The sound nodes live in `image/kernel/dts/pf1007-sensors-audio.dtsi`,
   included from `sun8i-a33-pf1007-blindAM.dts`. installer-ro and emmcE
   include blindAM, so they inherit the nodes. The DTB names do not
   change. The nodes are `&lradc`, `&codec`, `&codec_analog`, `&dai`,
   `&sound`, and `speaker_amp` (dtsi lines 14–53).

3. The amplifier on PH9 is driven by the kernel. The dtsi
   `simple-audio-amplifier` node (lines 14–18) gives `enable-gpios` as
   `<&pio 7 9 GPIO_ACTIVE_HIGH>`. `simple-amplifier.c` requests that GPIO
   with `GPIOD_OUT_LOW` and drives it only from `drv_event`: 1 on
   `POST_PMU`, 0 on `PRE_PMD`. The gpiolib consumer label is
   `dev_name(dev)`, which is `audio-amplifier`. `sound-name-prefix =
   "Speaker Amp"` is an ALSA widget prefix, not a GPIO label.
   `pf-hw-test amp` greps debugfs for `audio-amplifier`, `Speaker Amp`,
   or `PH9`. No userspace program toggles the pin.
   `pf1007-simple-amplifier-order.patch` sets the DRV widget `subseq` to 1
   so the headphone driver is up before the pin goes high.

4. A known mixer state is present at boot with no `amixer` (the initramfs
   has none). `pf1007-speaker-defaults.patch`, last in
   `image/kernel/patches/series`, writes the CAND1 route from the codec
   `.probe` callbacks when the two DT properties below are present. The
   dtsi sets both. The external amplifier stays off at idle because the
   preset never writes a DAPM power bit and never touches PH9. DAPM still
   powers the path for each stream. The player may still set the same
   controls by ioctl. `pf1007-snd speaker` writes the same end state, so
   a kernel without the preset still reaches it.

5. The dev-console hook stays a diagnostic. `tools/dev/pf1007-snd.c` has
   `list`, `set`, `speaker`, `mute`, `tone`, and `silence`.
   `tools/dev/pf-hw-test.sh` `diag` plays the clean tone, one hard-stop
   control, and a silence hold. `image/initramfs/gen.sh` packs both only
   when `PF_DEV_CONSOLE=1`. There is no player, no asset list, and no WAV
   decoder. `image/initramfs/init` is unchanged.

## What was imported

`patches/series` is the jadard panel driver, the DTB makefile line, then
four light and speaker patches:

- `pf1007-lradc-light.patch` adds the IIO driver that was validated on the
  frame. The driver logic is unchanged.
- `pf1007-sun8i-codec-analog-hp-diff.patch` adds the two analog switches
  the mainline headphone driver did not expose. The same control array is
  installed for every quirk that has a headphone output (A23/A33 and V3s).
  H3 uses the line output and does not install it.
- `pf1007-simple-amplifier-order.patch` changes only the power order of
  the external amplifier, described below.
- `pf1007-speaker-defaults.patch` writes the speaker route at probe on
  this board only. See the bindings and the table below.

`pf1007.config` sets the three `=y` lines named in the contract.
`linux-AM.config` is the old shipped reference and is left unchanged, so
a built `.config` differs from it by those three symbols plus
`CONFIG_SND_SIMPLE_CARD_UTILS`, and by the usual toolchain version and
capability lines.

## Light

The IIO device name is `pf1007-lradc-light`. The channel is
`in_voltage0_raw`, an integer from 0 to 63. On the frame, a dark reading was
5 to 7 and a flashlight reading was 51.

`platform/light.c` already looks up that exact name and accepts only 0..63.
A near-miss such as `pf1007-lradc-light2` is not the sensor. The lowest
`iio:deviceN` index wins when more than one directory matches.

## Device tree

`image/kernel/dts/pf1007-sensors-audio.dtsi` is included from
`sun8i-a33-pf1007-blindAM.dts`. blindAM is still the shipped DTB name.
`sun8i-a33-pf1007-installer-ro.dts` and `sun8i-a33-pf1007-emmcE.dts` include
blindAM, so they inherit the light sensor and the speaker. The DTB names do
not change.

The include enables the LRADC with compatible `pf1007,a33-lradc-light`, and
enables the codec, the DAI, and the sound card. The speaker amplifier is a
`simple-audio-amplifier`. Its enable GPIO is PH9, active high (`<&pio 7 9
GPIO_ACTIVE_HIGH>`). The driver requests that GPIO low, so the pin stays low
at idle and the power amplifier stays off until playback. The fex name for
the pin is `audio_pa_ctrl`.

The card routes the headphone output into both inputs of the amplifier and
both amplifier outputs to the internal speaker, and it keeps the existing
left/right DAC routes and the HP to HPCOM link.

`codec` is the label in `sun8i-a33.dtsi` (`allwinner,sun8i-a33-codec`).
`codec_analog` is the label in `sun8i-a23-a33.dtsi` under the PRCM
(`allwinner,sun8i-a23-codec-analog`). That analog node is the device the
analog component probes, so `component->dev->of_node` is the node the
volume property is read from.

### PF1007 speaker bindings

These two properties are out of tree. There is no binding yaml. They are
comments at the patch site and here.

- `pf1007,speaker-btl` on `&codec` (dtsi line 29). A boolean. Present: the
  digital probe writes the slot-0 DAC switches and the 0 dB volumes.
  Absent: that probe writes nothing.
- `pf1007,speaker-btl-hp-volume` on `&codec_analog` (dtsi line 34). A u32,
  accepted only in 0..44. The dtsi value is 32. Present and in range: the
  analog probe writes the whole analog row of the table below, using this
  number as the headphone volume. Absent, or present and outside 0..44:
  the analog probe writes nothing and, if the number is out of range,
  warns `outside 0..44`. A failed register write warns and does not fail
  probe.

32 is about -31 dB. The headphone TLV in `sun8i-codec-analog.c` is
`DECLARE_TLV_DB_SCALE(..., -6300, 100, 1)`, so step 32 is
-63 dB + 32 × 1 dB. Frame lowered the RAM-boot test to this level. The
app player scales in the digital domain. The final loudness calibration
is still Designer's open item Q51. The register field is 6 bits; this
tree stops at 44, the same cap as `pf1007-snd speaker`.

## Boot preset

The write is in `.probe`, gated by the properties above.

On the digital codec, `soc_probe_component()` (`soc-core.c`) calls
`snd_soc_component_probe()`, then `snd_soc_dapm_add_routes()` of the
static routes. `snd_soc_dapm_add_path()` connects a mixer path in
`dapm_connect_mixer()` → `dapm_set_mixer_path_status()`, which reads the
register, and connects a mux in `dapm_connect_mux()`. The digital write
therefore sits inside `sun8i_codec_component_probe()`, before that
function returns. `snd_soc_dapm_new_widgets()` runs later. It creates the
kcontrols (`dapm_new_mixer`, `dapm_new_mux`) and reads widget power when
`w->reg >= 0`. It does not re-read the mixer connection bits.

On the analog codec the mixer and headphone routes are added from inside
`.probe` (`sun8i_codec_analog_add_mixer`, `sun8i_codec_add_headphone`),
which is earlier than the static-route call above. The analog write is
the first statement of `sun8i_codec_analog_cmpnt_probe()`, before those
two calls.

`snd_soc_add_component()` assigns `component->regmap` from
`dev_get_regmap()` before the card probes the component, so `.probe` can
use `snd_soc_component_update_bits()`. The analog PR regmap
(`sun8i-adda-pr-regmap.c`) sets no `cache_type`, so the cache is
`REGCACHE_NONE` and the write hits the PRCM immediately. The digital
codec uses `REGCACHE_FLAT` and is cache-only until runtime resume. DAPM
reads that same cache, and `regcache_sync` pushes it later. The flat
cache starts at 0, and 0 is mute on `sun8i_codec_vol_scale`
(-12000 + 75×n, mute at 0), so the 0xa0 write is required. 0xa0 is 160,
which is 0 dB.

The masks touch only the bits in the table. They leave the DAPM power
enables alone: `DACAREN`, `DACALEN`, `RMIXEN`, `LMIXEN`, `HPPAEN`,
`HPCOM_FC`, `COMPTEN`, and `HP_VOLC` bit 7 (the PA clock gate). PH9
moves only in `drv_event`. At probe the headphone-amp and DRV widgets
stay unpowered, so the initial `STREAM_NOP` walk does not turn the
amplifier on.

`pf1007-snd mute` clears this route. After `tone` or `diag`, the speaker
stays in that muted state until the next `speaker` command or a reboot.
A player that expects the boot route sets the controls again.

| Control | Register | Bits | Boot value |
| --- | --- | --- | --- |
| AIF1 Slot 0 Digital DAC Playback Switch | `SUN8I_DAC_MXR_SRC` 0x130 | 15 (`AIF1DA0L`), 11 (`AIF1DA0R`) | 1, 1 |
| AIF1 DA0 Playback Volume | `SUN8I_AIF1_VOL_CTRL3` 0x058 | [15:8], [7:0] | 0xa0, 0xa0 (0 dB) |
| DAC Playback Volume | `SUN8I_DAC_VOL_CTRL` 0x124 | [15:8], [7:0] | 0xa0, 0xa0 (0 dB) |
| Headphone Playback Volume | `SUN8I_ADDA_HP_VOLC` 0x00 | [5:0] | 32 (about -31 dB). Bit 7 left alone |
| DAC Playback Switch | `LOMIXSC` 0x01, `ROMIXSC` 0x02 | bit 1 on each (`LOMIXSC_DACL` / `ROMIXSC_DACR`) | 1, 0 |
| Headphone Source Playback Route | `SUN8I_ADDA_DAC_PA_SRC` 0x03 | `LHPIS` bit 0, `RHPIS` bit 1 | 1 (Mixer), 0 (DAC) |
| Headphone Playback Switch | same 0x03 | `LHPPAMUTE` bit 2, `RHPPAMUTE` bit 3 | 1, 0 |
| Headphone L-to-R Negative Playback Switch | `SUN8I_ADDA_PAEN_HP_CTRL` 0x07 | `LTRNMUTE` bit 1 | 1 |
| Headphone R-to-L Negative Playback Switch | same 0x07 | `RTLNMUTE` bit 0 | 0 |

ALSA `snd_ctl_elem_id.name` is 44 bytes (`SNDRV_CTL_ELEM_ID_NAME_MAXLEN`):
43 usable characters plus a NUL. The two negative-switch names are 41
characters so they fit. The kernel `strscpy`s a longer name into that
field and warns; userspace `copy_name()` then never reaches the ioctl.

`SOC_DOUBLE(..., max, 0)` and `SOC_SINGLE(..., max, 0)` store the switch
value in the register bit. The headphone source enum text is `"DAC"`,
`"Mixer"`, so 0 is DAC and 1 is Mixer. `DAC Playback Switch` is
`SOC_DAPM_DOUBLE_R` on `LOMIXSC`/`ROMIXSC` at shift `LOMIXSC_DACL` (bit 1).
That shift is `ROMIXSC_DACR` on the right register. Left takes the left
DAC. Right does not take the right DAC.

## Speaker wiring

The speaker is a mono amplifier wired differentially across HPOUTL and
HPOUTR (BTL). Stock Android drives the right pin as the inverse of the
left: analog register 0x07 bit 1 (`LTRNMUTE`) set, bit 0 (`RTLNMUTE`)
clear, left headphone source Mixer, right headphone muted, and the PH9
amplifier enabled last. The tone writes the same samples to both
channels. The left-to-right switch does the inversion.

`pf1007-snd speaker` applies the table above, in that order, with
headphone volume default 32, refused above 44. It is idempotent: writing
the same values the kernel already stored is harmless, and it still
works when the DT properties are absent.

`mute` is the reverse safe state: headphone switch and volume off, both
negative switches clear, DAC switch off, headphone source route off.

## Dev-console hardware check

`tools/dev/pf1007-snd` is built into `out/frame` with the other frame tools.
It is packed only when `PF_DEV_CONSOLE=1` is passed on the make command line.
`tools/dev/pf-hw-test.sh` is packed the same way, as `/usr/bin/pf-hw-test`.
`image/initramfs/list.txt.in` does not name either file. A release initramfs
does not contain them. The init template is unchanged.

On the USB serial shell of a dev-console image:

1. Dark room: `pf-hw-test light`. Expect a raw reading around 5..7.
2. Flashlight on the sensor: `pf-hw-test light`. Expect a raw reading around
   51, still inside 0..63.
3. Set brightness to Auto, then `pf-hw-test light-watch 30 1`. The backlight
   value on each line should follow the light reading.
4. Silence at idle. Run `pf-hw-test amp`, then `pf-hw-test tone`, then
   `pf-hw-test amp` again. The speaker should be quiet before the tone and
   quiet again after it.
5. Crackle check: `pf-hw-test diag` (optional count N, default 10, bounds
   1..20). It runs `speaker`, then N clean 1 kHz tones with a 1 second gap
   between them, then one hard-stop control, then `silence 3000`. The
   clean tones and the hard-stop pass `--keep-route` so they do not mute
   the analog path between plays. `silence` mutes that path while zeros
   are still being written, then drains. Mute always runs at the end.
   Frame listens and reports to Nick. The tool prints the pass condition
   and does not decide only when the full sequence finishes: 0 of N with
   a crackle at the end; the control crackles at least once; the silence
   pop is Nick's judgement. If playback never starts, it prints
   `diag: playback never started` and no pass text. If a later step
   fails, it prints `diag: aborted after N of M tones`.

The clean tone (`tools/dev/pf1007-snd.c`, `LEAD_MS` 100, `ATTACK_MS` 10,
`RELEASE_MS` 60, `TAIL_MS` 100) is 1000 Hz by default. The sounding part
defaults to 1000 ms (clamped 50..5000). In front of that are 100 ms of
zeros and a 10 ms linear attack. A 60 ms linear release ends on exactly
0. Then 100 ms of zeros. Playback writes one extra full period of zeros
after those samples, applies the analog mute while zeros are still in
flight (unless `--keep-route`), writes one more zero period, then drains
and closes. `--raw` includes the lead and the tail in the file length
and does not mute. Peak level is refused above 30 percent of full scale.
Frequency must be 50..4000 Hz.

`tone --hardstop` is the control. It has no lead, no attack, no release,
and no tail. The sine is cut on a non-zero sample (a quarter-period
boundary when the rate divides evenly). It prints `CONTROL TONE, never
ship`. `silence` (default 3000 ms, bounds 100..10000) opens the PCM,
writes zeros, mutes the analog route while zeros are still playing,
writes one more zero period, then drains and closes, so the amplifier
walks through on and off with no signal.

## Crackle

On 2026-10-30 the stock-style recipe (CAND1) produced a clear beep. There
was a crackle at the end of the tone. The notes attribute that to the
amplifier and codec powering down: PH9 going off, and the headphone
amplifier going off, at stream stop. Three source facts update that.

(i) No power-down delay is in effect. `soc-core` copies the `pmdown_time`
module parameter (default 5000) onto `rtd->pmdown_time`.
`snd_soc_runtime_ignore_pmdown_time()` in `soc-pcm.c` returns true when
that value is 0, when the DAI link sets `ignore_pmdown_time`, or when no
component on the runtime has `driver->use_pmdown_time`. None of
`sun8i-codec.c`, `sun8i-codec-analog.c`, `simple-amplifier.c`,
`simple-card.c`, `simple-card-utils.c`, `sun4i-i2s.c`, or
`soc-generic-dmaengine-pcm.c` set that flag. `snd_soc_dapm_stream_stop()`
then calls `SND_SOC_DAPM_STREAM_STOP` immediately. The design note's
hypothesis of a crackle about five seconds after stop does not apply to
this kernel. There is no clean DT property for `pmdown_time` on
simple-card, and this tree does not add one. Confidence: high from the
source. It has not been timed on this image.

(ii) Power-down order is already external amplifier, then headphone
amplifier, then DAC. `dapm_seq_compare()` orders by class
(`dapm_down_seq`: `out_drv` before `dac`), then by `subseq` descending,
then by register number. `SND_SOC_NOPM` is -1, so a DRV widget at
register -1 sorts ahead of the headphone driver at register 0x07 when
`subseq` matches. `pf1007-simple-amplifier-order.patch` sets DRV
`subseq` to 1 (the headphone driver stays 0). On the way down, subseq 1
is still first, so PH9 goes low in `drv_event` `PRE_PMD` before
`HPPAEN` is cleared. Power-up was the wrong way around: with equal
`subseq`, register -1 sorted before register 7, so PH9 went high before
the headphone driver. The headphone driver waits 700 ms in
`sun8i_headphone_amp_event()` `PRE_PMU` and only then returns. With
`subseq` 1, power-up is that wait, then PH9. Confidence: high from the
source.

(iii) What can still crackle, and how `diag` separates it. Confidence
is a source reading, not a measurement on this tree.

- A click when PH9 falls while the headphone common-mode voltage is
  still up. Medium. The order above already drops PH9 before `HPPAEN`
  clears. `HPCOM_FC` and `COMPTEN` are separate supplies, and the preset
  does not touch them, so their timing against PH9 is whatever DAPM
  does for those supplies. `silence 3000` is the listen for the on/off
  pop with no samples playing.
- The anti-pop bits left at reset: register 0x07 bit 2
  (`SUN8I_ADDA_PAEN_HP_CTRL_PA_ANTI_POP_CTRL`) and register 0x0e bit 0
  (`SUN8I_ADDA_RES_PA_ANTI_POP_CTRL`). High confidence that this tree
  leaves both alone; mainline never programs them. Whether either bit
  is the click is unknown (low, as a named cause).
- A hardware DAC-off step. Lower. The clean tone ends on sample 0 and
  then holds 100 ms of zeros, which shrinks the step into the stop.
  Standalone `tone` and `silence` then mute the analog controls while
  extra zeros are still being written, so DAPM PRE_PMD runs on a muted
  path. Diag clean tones and the hard-stop pass `--keep-route` and still
  drain with the route up; that is the crackle check.
- A hard cut in the file itself. The clean envelope excludes that when
  the clean tones are quiet at the end and the hard-stop control
  crackles. If the clean tones and the control both crackle, the cause
  is under the file. If neither crackles, the check is inconclusive.

Whether any leftover crackle is acceptable for v1 is Nick's decision.

## Still to measure on the frame

These items are not confirmed on hardware with this tree:

- The light device appears under the new name and the dark and flashlight
  readings match the range above.
- Auto brightness follows `pf-hw-test light-watch`.
- `pf-hw-test amp` shows the PH9 line low before a tone and low again
  after it, and low at idle after boot with no playback. The match is
  the gpiolib consumer `audio-amplifier` (the DTS node name). `Speaker
  Amp` is the ALSA widget prefix, not the GPIO label.
- The boot preset is audible on the first tone with no `speaker` command
  before it, and the speaker is silent at idle.
- `pf-hw-test diag`: how many of the clean tones crackle at the end,
  whether the hard-stop control crackles, and what the 3 second silence
  sounds like.

If a crackle remains, the useful things to record are when it happens
(start, end, or both), which of the three diag stages it belongs to, and
the PH9 level at that moment.
