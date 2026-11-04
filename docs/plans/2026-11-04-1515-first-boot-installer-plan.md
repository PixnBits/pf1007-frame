# First-boot installer (Phase 1)

## Goal
A fresh release SD card backs up the stock eMMC (read-only), extracts Wi-Fi and touch firmware onto `p1/firmware/`, loads touch, and asks whether to install. Nothing in this change writes the eMMC or any block device. Unknown firmware hashes warn and continue. Wi-Fi is never started in `pf_firstboot` modes.

## Wrong if
Any installer path writes the eMMC, a boot partition, or a `/dev` node. Test mode accepts `[ -b ]` or a `/dev/*` path. Real mode runs without `pixnbits,pf1007` in the device-tree compatible, or resolves mmc by number instead of `1c0f000.mmc` / `1c11000.mmc`. The eMMC is read before every block node reports `ro=1`. An unknown hash is a hard error, or the installer uses `extract-firmware.sh` image-mode / `PF_ALLOW_UNKNOWN_FIRMWARE`. `insmod aic8800*` or `wpa_supplicant` runs under `pf_firstboot`. Vendor firmware, secrets, MACs, CIDs, or host paths land in the tree. New third-party sources are added. `tools/frame/*` non-proposed scripts or stock-frame init change. `image/initramfs/init` grows more than a `pf_firstboot=` hook. `known-failing.txt` or `visual-diff-allow.txt` grow. `_test_` symbols are added to `frame` or `frame-dev`. Existing firmware gates, 143 mutations, or `make frame-hook-check` break.

## Decisions

### Scope split
- This change owns backup, extraction, consent, the target interface, error screens, the report, and the issue form.
- `targets/install.sh` is a stub: `apply` refuses to write and the UI says the install is not available in this build. Wipe primitives and eMMC install are #64.
- `mount -o ro,noload` is real mode only. Tests extract with `fwtool` and `debugfs` on regular files.

### Devices and gates
- Test mode (`PF_INSTALLER_TEST=1`): every device is a regular file; sysfs is `$T/sys`. Scripts refuse `[ -b ]` and `/dev/*`.
- Real mode: refuse unless `/proc/device-tree/compatible` contains `pixnbits,pf1007` and the SD / eMMC nodes resolve under `1c0f000.mmc` / `1c11000.mmc`.
- eMMC read-only gate (E-10) runs before any eMMC read.
- `PF_FAULT=<step>:<kind>` injects `kill`, `ioerr`, `corrupt`, or `full`.

### Layout
- Release image MBR label-id `0x50f10071`, 1121 MiB:
  - p1 1–65 MiB ext2 `PFBOOT` (unchanged range)
  - p2 65–1089 MiB ext4 `PFDATA` (unchanged range)
  - p4 1089–1121 MiB FAT16 `PFREPORT`, built on the host with in-tree `tools/fw/mkfat16.c` (no dosfstools/mtools)
  - `p1/firstboot/` present; no vendor firmware
- First boot adds p3 (1121 MiB to end, ext4 `PFBACKUP`) only when `p1/firstboot/` exists, the MBR matches the release entries with p3 empty, and the label-id matches. After the MBR write, p1/p2/p4 start, size, and content hash must be unchanged before `mke2fs`.

### Backup and extract
- Two streamed passes of the eMMC user area (plus boot0, boot1, ext_csd). Pass 1 == pass 2 == `zcat | sha256` (E-06). Host/frame helper `tools/fw/streamstat.c` hashes, counts non-zero bytes, and copies stdin to stdout so busybox need not use bash process substitution.
- Space: E-03 before the copy; E-07 if the measured non-zero size does not fit (`nonzero×1.02 + 256 MiB + boot0 + boot1`).
- Extract from the backup file (test) or the read-only eMMC system partition (real, `mount -o ro,noload`). `check-firmware.sh` is used as-is (warn, exit 0). Unknown hashes are recorded as `N warnings (unknown versions, continuing)` and the run continues to `firmware.done`.
- Markers: temp file, fsync, rename, directory fsync; sha256-verified each boot. A bad marker is deleted with that step's outputs and the step re-runs. A second failure is E-13.

### Watchdog, touch, Wi-Fi
- Feed the 16 s watchdog only while progress advances. Three consecutive watchdog resets on the same step are E-14. Tests use a fake watchdog file.
- Touch: copy `p1/firmware/silead/*` to `/lib/firmware/silead/`, `insmod silead.ko` when `SILEAD=m`. One automatic reboot via `touch.reboot`. Then E-31. The sysfs-bind path for `SILEAD=y` is coded but unverified on the frame.
- No `insmod aic8800*` and no `wpa_supplicant` in `pf_firstboot` modes.

### UI, report, targets
- Separate binary `src/installer/` (fbdev + pinned LVGL, no network objects). Test mode dumps screen text. Error screens need no touch. QR of the issue URL is an in-tree encoder (`src/installer/qr.c`).
- Report: `PFREPORT/pf1007-report.txt` plus `p2/log/firstboot.log`. `lib/sanitize.sh` masks MAC, CID/serial, secret key=value, and UDISK names on every PFREPORT line.
- `PF_EMMC_TARGET=install|wipe|none` (default `install`) is written to BUILDINFO. This change ships `none` and the `install` stub.

### Kernel / DTB / boot
- Rework `pf1007-mmc-readonly.patch` so RO applies only when the host DT node has `pf1007,force-ro`. Declarations stay before any early return. Apply this patch and `sunxi-mmc-no-ddr.patch` (they are dry-run only today).
- New `sun8i-a33-pf1007-installer-ro.dts`: blindAM + mmc2 enabled, 4-bit SDR, `pf1007,no-ddr`, `pf1007,force-ro`. blindAM keeps mmc2 disabled. installer-rw and emmc DTBs stay #64.
- Fragment `CONFIG_TOUCHSCREEN_SILEAD=m`. Default `PF_SILEAD=m`. `silead.ko` is packed in the initramfs. `linux-AM.config` SILEAD line follows the fragment; a docker olddefconfig comparison is unverified here.
- `boot.cmd`: no `firstboot` dir keeps today's standalone path. No valid `firmware.done` loads installer-ro + `pf_firstboot=auto` (no `pf_standalone`). Otherwise blindAM + `pf_firstboot=auto` for consent. `decision=install` still uses that path until #64. U-Boot `CMD_TEST` is unverified; file presence uses `load`.

### Initramfs
- `image/initramfs/init` gains only a `pf_firstboot=` hook that runs `pf-firstboot.sh` and skips `pf-standalone.sh`. The `PF_DEV_CONSOLE` marker is unchanged.
- Pack installer scripts, `fwtool`, `streamstat`, `pf1007-installer`, `check-firmware.sh` (as `image/installer/check-firmware.sh` so the cpio forbidden grep does not see `tools/fw/`), `firmware.sha256`, and `silead.ko`. Allow `silead.ko` in `image_cpio_forbidden_lines`.

### Tests and mutations
- `tests/installer/{test_resume,test_errors,test_layout,test_no_wifi,test_sanitize,test_issue_form,test_unknown_hash}.sh` plus FAT16/QR/streamstat host tests. Fixtures are generated under `$TMPDIR` from `tests/fw/make_fixture_emmc.py` (plus eGON at 8 KiB, fake boot0/boot1/ext_csd, fake SD MBR). Gitignored.
- Resume R1–R9 and one error case per E-code. Each error case: E-code on the screen dump, sanitized report, fake eMMC sha256 unchanged, no Wi-Fi start.
- Unknown-hash installer path: warn, record `N warnings (unknown versions, continuing)`, write `firmware.done`.
- New `tools/check_installer_mutations.sh` (wired into `make test`) for the new guards. Existing `tools/check_image_gate_mutations.sh` keeps the 143 firmware/image mutations.

## Release outputs that change
- `zImage`: MMC patches applied; SILEAD=m so silead is a module.
- `sun8i-a33-pf1007-installer-ro.dtb`: new, copied to `p1/`.
- `sun8i-a33-pf1007-blindAM.dtb`: rebuilt; mmc2 still disabled.
- `sun8i-a33-pf1007-emmcE.dtb`: rebuilt; `pf1007,no-ddr` now has an applied patch.
- `uInitrd` / `p1/uInitrd`: installer, fwtool, streamstat, silead.ko, firmware.sha256.
- `p1/boot.scr`, `p1/firstboot/`, `p1/BUILDINFO` (`PF_EMMC_TARGET`).
- `pf1007-sd.img`: 1121 MiB, p4 PFREPORT, `p1/firstboot/`.
- `linux-AM.config`: `CONFIG_TOUCHSCREEN_SILEAD=m` (docker-olddefconfig unverified).
- `out/image/modules/silead.ko`: new, when the kernel is built.

## Verify
Docker-free, serial: `tests/installer/*.sh`, `tests/fw/*.sh`, `sh tests/check_image_gates.sh`, `tools/check_installer_mutations.sh`, `tools/check_image_gate_mutations.sh`. Host `cc -std=c11 -Wall -Wextra -Werror -O2` of new C, plus ASan/UBSan on mkfat16, streamstat, and the QR encoder with malformed input. `git status` shows no `out/` and no generated fixtures. No `make test`, no `make image-*`, no docker, no device.

## Open questions
- U-Boot `CMD_TEST` with filesystem support on the shipping build.
- Touch hot-load: `insmod silead.ko` vs sysfs bind vs reboot (frame test 1).
- Whether `linux-AM.config` needs more than the SILEAD line after olddefconfig.
- Backup `MANIFEST.txt` records size plus sha256; `extract-firmware.sh` gzip mode still expects `sha256  basename` only.
- Backup encryption (already out of scope).
