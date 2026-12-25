# Light sensor

The image kernel exposes the LRADC ambient-light channel as an IIO device.
The UI already reads that device (`platform/light.c`) and drives auto
brightness from it. This note is the image side of that contract.

## Device

The IIO device name is `pf1007-lradc-light`. The channel is `in_voltage0_raw`,
an integer from 0 to 63. On the frame, a dark reading was 5 to 7 and a
flashlight reading was 51.

`platform/light.c` looks up that exact name and accepts only 0..63. A
near-miss such as `pf1007-lradc-light2` is not the sensor. The lowest
`iio:deviceN` index wins when more than one directory matches.

## Auto brightness

`platform/light.c` maps a reading to a backlight percent. Saturation is raw 57.
By day, raw 0 is 10% (level 1 of 10) and raw 57 and above are 100% (level 10).
Below 57 the percent is `10 + raw * 90 / 57`. The percent and the level do not
decrease as raw increases. Night still clamps the percent to 8–35%. The UI
samples about once a second: the median of the last five good readings, then
an EMA of one quarter on that raw value. It writes the backlight when the
percent moves by 4 points or more. `pf-hw-test` prints the raw value and the
backlight sysfs already set. It does not apply this curve.

## Kernel

`image/kernel/patches/pf1007-lradc-light.patch` adds the driver. It is built
in: `image/kernel/pf1007.config` sets `CONFIG_PF1007_LRADC_LIGHT=y`.
`linux-AM.config` is the old reference and does not set that symbol, so a
built `.config` differs from it by that one symbol plus the usual toolchain
lines. `tests/check_image_kernel_config.sh` rejects `=m`.

`image/kernel/dts/pf1007-lradc-light.dtsi` is included from
`sun8i-a33-pf1007-blindAM.dts`. It sets `&lradc` to compatible
`pf1007,a33-lradc-light` and `status = "okay"`. installer-ro and emmcE include
blindAM, so they inherit the sensor. The DTB names do not change.
`kbuild-patch.sh` copies the whole `dts/` directory into the kernel tree.

## Dev console

`tools/dev/pf-hw-test.sh` is packed as `/usr/bin/pf-hw-test` only when
`PF_DEV_CONSOLE=1` is passed on the make command line.
`image/initramfs/list.txt.in` does not name it. A release initramfs does not
contain it.

On the USB serial shell of a dev-console image:

1. Dark room: `pf-hw-test light`. Expect a raw reading around 5..7.
2. Flashlight on the sensor: `pf-hw-test light`. Expect a raw reading around
   51, still inside 0..63.
3. Set brightness to Auto, then `pf-hw-test light-watch 30 1`. The backlight
   value on each line should follow the light reading.

`light` prints `light raw=N`. Exit 2 means no device, 3 means unreadable, and
4 means outside 0..63. `light-watch` defaults to 30 seconds and a 1 second
interval. Each line is `t=<s> raw=N backlight=B/MAX`.
