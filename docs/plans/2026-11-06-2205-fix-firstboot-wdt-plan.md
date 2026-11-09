# First-boot watchdog hold and breadcrumbs

## Decisions

- Hold one watchdog fd for the whole first-boot run, including the error screen. Feed it on that fd. Never open, write `k`, and close.
- Magic-close (`V`, then the last close) only on a clean finish or the existing one-shot touch reboot. A failure does not reboot and does not drop the fd.
- Do not open the watchdog from the `pf_hwboot` deadman when `pf_firstboot=` is its own cmdline token.
- E-14 is unsupported here. Do not read bootstatus and do not honor `PF_WDT_RESET`.
- Root shell on `ttyGS0` stays behind `PF_DEV_CONSOLE=1` plus the existing confirm flag. Release init and cpio list stay free of `getty` and `ttyGS0`. Progress lines use a nonblocking write to `ttyGS0` and `/dev/kmsg` and do not wait for a host.
- Breadcrumbs start in `image/initramfs/init` after the mounts. RAM spool first. Persist to SD p4 and p2 only after the strict `1c0f000.mmc` / type `SD` / `pixnbits,pf1007` resolve. Never mount the eMMC. Do not log success before that persist. Sanitize every line.
- Per-file sync is the busybox `fsync` applet, or `busybox sync FILE` with no `-f`. `sync -f` is `syncfs`.
- Tests drive the real feed and sleep helpers with a fake clock. No hardware, no wall-clock 16s sleep.
- p4 mount is `-t vfat` and bounded by `timeout 20`. vfat is built in. An empty r3 PFREPORT is consistent with a reset before the first write. It is not evidence the eMMC was missing, and the p1/p2 timestamps use the device clock.

## Out of scope

- Vendor firmware, eMMC writes, stock-frame init, `mkrd-blind.sh`, push, PR.
- Claiming the r3 board lost its eMMC.

## Tests

- `tests/installer/test_wdt_budget.sh`: 16s gap without a feed fails; a fed 20s sleep passes; an open/write/close reversion fails. Wired into `make test` and `tools/check_installer_mutations.sh`.
- `tests/installer/test_trace.sh`, `tests/installer/test_fsync.sh`.
- Release console: `tests/check_image_console.sh`.
- Existing `tests/installer/test_*.sh` stay green. E-14 is no longer an env-triggered screen.

## Risks

- A killed feeder plus a closed fd without `V` rearms the r3 bug. Disarm only after the feeder has stopped, and only on purpose.
- GNU `sync FILE` on the host is not `fsync`. The helper must not call it.
- The dev shell is a privileged console. Docs say it needs CISO review and is absent from release.
