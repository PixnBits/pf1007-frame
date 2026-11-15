# Initramfs

`init` is the template. `image/initramfs/gen.sh` writes
`out/image/initramfs/init` on the host, with no Docker. `PF_DEV_CONSOLE` unset
or `0` drops the marker and does not mention the USB serial shell. `1` is
accepted only with `PF_DEV_CONSOLE_CONFIRM=1` (the Makefile sets that when the
flag is on the make command line) and writes
`out/image-devconsole/initramfs/init`, with one early log and one
`setsid getty` on that port. That getty is a root shell. The same flag also
packs `/usr/bin/pf1007-snd` and `/usr/bin/pf-hw-test`. `list.txt.in` does not
name them. That dev image needs CISO review before it is shared. Release init
and the cpio list do not contain the shell or those two tools. Progress lines
are mirrored from the installer library with
`pf1007-installer --nbwrite` (`O_NONBLOCK` on `/dev/kmsg` and `/dev/ttyGS0`).
That mirror is not a shell and does not wait for a host.

`list.txt.in` is the cpio list. `@IMAGE@` and `@FRAME@` become repo-relative
paths. Directories sort before the files that need them.

## Removed from today's init

These blocks are not in the template. The pf_standalone path, the watchdog
feeder, the backlight helpers, the black framebuffer fill, the touch IRQ log,
the i2c poll, the read-only eMMC identify path, the thermal guard, and the
dmesg snapshots stay.

| Block | Reason |
|---|---|
| Display tests (`pf_slide`, `pf_demo`, `pfshow`, `pfcal`, `pfslide`, and the `pfdiag` colour bars) | Those programs are not in this image. The non-diagnostic path still fills fb0 with zeros. |
| `pfinfo` status dump | `pfinfo` is not in this image. |
| `evdump` touch logger | `evdump` is not in this image. The IRQ log and the i2c poll stay. |
| Lab Wi-Fi probe, scan, and associate stages | Lab-only cmdline paths. They named a lab network and a fixed station address, and they loaded firmware that this image does not contain. Product Wi-Fi is `pf-standalone.sh`. |
| `pf_measure` / `pfmeasure` | That program is not in this image. |
| Unconditional serial getty | Built only when `PF_DEV_CONSOLE=1`. |

Diag binaries and vendor firmware are not in the cpio list. The list installs
`/lib/modules/aic8800_bsp.ko` and `/lib/modules/aic8800_fdrv.ko`. It does not
install AIC firmware. `regulatory.db` and `regulatory.db.p7s` are the signed files
from the pinned wireless-regdb tarball. `install-timeset.sh` is included; on
the device `pf-standalone.sh` sets the timeset mode itself. `getent` is not a
busybox applet and is not installed.
