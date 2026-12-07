# First boot

A release SD card backs up the stock eMMC (read only), extracts Wi-Fi and
touch firmware onto `p1/firmware/`, loads touch, and asks whether to install
PF1007. The eMMC is never written in this phase. The install step is a later
issue.

## Flow

1. Flash the release image and power on with the card inserted.
2. While `firstboot/.present` exists, U-Boot loads `sun8i-a33-pf1007-installer-ro.dtb` and sets `pf_firstboot=auto`. `firmware.done` does not change the DTB. Without `.present`, U-Boot loads `blindAM.dtb` and sets `pf_standalone`.
3. The installer identifies the SD (`1c0f000.mmc`) and eMMC (`1c11000.mmc`),
   waiting up to 15 s (`PF_MMC_WAIT_S`) for mmc probe. That wait feeds one
   held watchdog fd. It mounts PFREPORT (SD p4, vfat, 20 s bound) before the
   eMMC resolve so an E-01 still lands on the card. It
   checks that every eMMC block node is `ro=1`, adds `PFBACKUP` (p3) on a
   fresh card, reads the eMMC twice, and stores a gzip of the user area plus
   boot0, boot1, and ext_csd. boot0 and boot1 are backed up as block devices.
   On a later boot, p3 is mounted at `/backup` with `mount -t ext2 -o rw`.
   A missing mountpoint directory does not reformat p3. If the p3 slot is
   written but the partition has no ext superblock and no backup markers,
   it is formatted with the initrd mke2fs (`-F -b 4096 -i 8388608 -L PFBACKUP`, ext2)
   and the run continues. That mke2fs has no `-t`. The kernel has no
   separate ext2 driver (`CONFIG_EXT2_FS` is off); ext2 mounts through
   ext4 (`CONFIG_EXT4_FS` and `CONFIG_EXT4_USE_FOR_EXT2`), the same way
   PFBOOT does. The format is kept only when magic 0xEF53 is at byte 1080
   and the 16-byte label at byte 1144 is PFBACKUP. A format or superblock
   failure is E-18. The log records `mkfs rc=<status>`. A mount failure
   is E-07. After the p3 MBR write, a first-party helper
   adds the kernel p3 node with `BLKPG_ADD_PARTITION` (BusyBox has no
   `partx`/`sfdisk`; `blockdev --rereadpt` returns EBUSY while p1, p2, and
   p4 stay mounted). SD size for the p3 length comes from sysfs/blockdev
   bytes divided by 512.
4. Firmware is copied from the SD p3 backup (`emmc-user.img.gz`) to
   `p1/firmware/`. Only a prefix of that gzip is decompressed (default
   1280 MiB, past the end of the stock system partition). The work file is
   sparse-extended to `raw_bytes` and then removed. Extract fails with E-08
   if the system volume ends past the prefix, and with E-09/E-12 if a dumped
   firmware file is all zero bytes. An unknown hash prints a
   warning and continues. Wi-Fi is
   not started. `PF_EMMC_TARGET` must be `install` (default) or `none`.
5. Touch firmware is installed and `silead.ko` is loaded. One automatic reboot
   is allowed if the input device is missing. That reboot writes `V` and
   closes the watchdog fd first. Any other failure leaves the error screen
   up and does not reboot.
6. Consent: Next, then Install (hold 3 s) or Not now. Install is not available
   in this build. Not now writes `decision=notnow` and asks again next boot.
   The frame installer binary does not read an environment variable or a
   command-line flag to choose Install or Not now. That choice comes from
   the touch UI.

## Card layout

MBR label-id `0x50f10071` (bytes at 440–443: `71 00 f1 50`, checked as
`7100f150`):

| part | range | fs | label |
|---|---|---|---|
| p1 | 1–65 MiB | ext2 | PFBOOT |
| p2 | 65–1089 MiB | ext4 | PFDATA |
| p4 | 1089–1121 MiB | FAT16 | PFREPORT |
| p3 | 1121 MiB–end | ext2 | PFBACKUP (created on first boot) |

## Reading the backup on Linux

The backup is `PFBACKUP/emmc-user.img.gz`, a gzip of the raw eMMC user area.

```
zcat emmc-user.img.gz | dd of=restore.img bs=4M
```

`MANIFEST.txt` lists sha256, size, and name for each backup file. Later lines
may record `raw_sha256=` (the uncompressed eMMC image), `raw_bytes=` (its
size), and `gz_hashed_mtime=` (the gzip file's mtime when that hash was
taken). `backup.done` is the sha256 of that manifest.

## Why integrity is preserved

The gzip hash in `MANIFEST.txt` is the SHA-256 of the bytes that were just
decompressed and compared with both independent raw eMMC reads in that same
run. pass1, pass2, and the decompressed stream have to be equal. That check
is stronger than hashing the gzip again after the fact. `backup.done` binds
the manifest, so the recorded hash is bound to the marker.

On a later boot every listed file must exist and have the listed size. For
`emmc-user.img.gz` the installer skips a new SHA-256 only when the manifest
has a `gz_hashed_mtime` line, `stat` of the gzip still equals that value,
`PF_FORCE_REHASH` is not 1, and no `verify.fail` marker is in the firstboot
directory. Any other case (an old manifest with no mtime line, a different
mtime, a forced rehash, or `verify.fail`) hashes the gzip and compares it
to the manifest.

Residual risk, stated as it is: silent bit-rot that preserves size and
mtime is not detected on later boots. A full hash runs again when the mtime
changes, when `PF_FORCE_REHASH=1`, or when `verify.fail` is present.
That shortcut is only this later-boot check.

## Install

The file-backed install writes a regular file only when the test gate
allows it (`PF_INSTALLER_TEST=1` and `PF_EMMC_NODE` is that regular file).
Tests never use a block device. Production writes the eMMC user-area node
only when armed (`docs/EMMC-ARMING.md`). The record and the boot0 pin match, so arming is true. A production user-area write still requires the runtime SD-boot proof. A `brom-sd-first` file is not that proof. The installer boot still loads the read-only DTB. The kernel can open the main user area for the rest of that boot only through the one-way release in that document. Once the backup
is verified, a check of the backup starts in the background, while Wi-Fi
and touch files are copied and before the consent screens, when the work
directory is RAM-backed (tmpfs, ramfs, or the initramfs root). Otherwise
the check is skipped and one line is written to the log. It only reads the
backup. The consent screens show how far that check has got. Choosing
Install after the check has passed goes on to the install step. A failed
check shows E-21 or E-22. The write order is in
[EMMC-INSTALL.md](EMMC-INSTALL.md) and
[EMMC-UBOOT-CONTRACT.md](EMMC-UBOOT-CONTRACT.md). A frame test that writes
the eMMC needs the owner's explicit yes.

## Before an eMMC write

Install preflight refuses unless `MANIFEST.txt` has one valid `raw_sha256`
and one valid `raw_bytes`. It then always reads the whole `emmc-user.img.gz`,
checks that hash and size against the first manifest line, and decompresses
the gzip to check the raw hash and the raw byte count. It does not use size
and mtime, and it does not look at `PF_FORCE_REHASH`. The size and mtime
shortcut is only the later-boot `backup.done` check. A failed check is
E-21 when the backup fails its check, or E-22 when the backup is missing
or incomplete. E-20 on the consent path is the screen after a check that
passed when this boot cannot install. The write path maps a failed
preflight to E-20 and does not write. The check does not write the card.
A result from the background check is not kept for a later boot and is
not a write precondition.
tests/installer/test_emmc_write_tripwire.sh fails if an unguarded write to
an eMMC device node or to hardware boot0 is reachable from the installer.

## SHA-256 speed

Pass 1 and verify spend their time in `streamstat`. The frame binary uses the ARMv7 SHA-256 block function from Linux `arch/arm/crypto/sha256-armv4.pl` (vendored under `third_party/sha256-armv4`, GPL-2.0). The digest is SHA-256, bit for bit the same value as the portable C implementation, so an existing backup and its `MANIFEST.txt` stay valid. The host tool used by tests stays on the C implementation.

At runtime the frame picks NEON when the kernel reports `HWCAP_NEON`, otherwise the integer ARMv7 block function. If that implementation fails its in-process self-check, `streamstat` writes one warning to stderr naming the failed `impl` and continues with the C function. It does not emit a digest from an implementation that failed the check. The stat file gains a last line `impl=c`, `impl=arm`, or `impl=neon`. Pass 1 logs that line when it is present (`pass1 impl=neon`).

On the frame, from the installer dev console (`PF_DEV_CONSOLE=1`, shell on `ttyGS0`; release builds have no shell), run:

```sh
/usr/bin/streamstat --selftest
```

`/usr/bin/streamstat` is the initramfs path in `image/initramfs/list.txt.in`. The command does not read stdin and does not write a file. On the A33 the expected stdout is:

```text
impl=c ok
impl=arm ok
impl=neon ok
```

A CPU without NEON prints `impl=neon skipped (no HWCAP_NEON)` and still exits 0. Any `FAIL` line means the hash path is not usable. How the assembly is generated, and how to time a few hundred megabytes on the frame, is in `third_party/sha256-armv4/README.md`. `make test` runs the ARMv7 known-answer test and SHA mutations with `PF_REQUIRE_KAT=1` so a skip is a failure.

### Step time hints

The progress screen shows a time hint for each step, and the keep-plugged-in
line says about 55 minutes in all. They come from a timed run on the frame:
ready 28 s, pass 1 11 min 54 s, pass 2 23 min 45 s, verify 11 min 44 s,
manifest 36 s, extract 2 min 52 s, 51 min 41 s in all. The hints are 1, 12, 24,
12 and 3 minutes. Re-time them if the backup path changes again.

## Privacy

The p3 backup is a full eMMC dump. It stays on the SD card and must never be uploaded.
It contains the original system, which may include saved Wi-Fi
passwords and account data. Anyone with the card can read it. Keep the card
safe. The installer has no upload path. The report and the install-failure
issue must never include the backup. Copy only `pf1007-report.txt`. That file
is sanitized (MAC, CID/serial, secret key=value, addresses, and UDISK names are masked).
`pf-boot.log` on PFREPORT and on p2 `/log` uses the same masking. Kernel excerpts
are a bounded allowlist of mmc, silead, and pf1007 driver lines (16384 input
bytes, 240 bytes per line, 32 lines). Command lines, credentials, SSIDs,
addresses, and identifiers are dropped before that mask. The same selector
feeds the report, the failure breadcrumb, and the dev-console early dump.

## Watchdog

sunxi's hardware timeout is 16 s. `CONFIG_WATCHDOG_NOWAYOUT` is off and
`WDIOF_MAGICCLOSE` is set, so a close stops the timer only after a write that
contains `V`. `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y` and
`CONFIG_WATCHDOG_OPEN_TIMEOUT=0`: if the bootloader left the timer running,
the kernel feeds it until the first userspace open, then stops, because this
driver sets no `max_hw_heartbeat_ms`.

First boot opens `/dev/watchdog` once and keeps that fd. A background loop
writes a keepalive about every 4 s, including while an error screen is up.
The fd is closed only after `V` is written, and only after the boot log is on
the card, or just before the one touch reboot. Closing it any other way
leaves the timer armed.

The `pf_hwboot` deadman in init is a different held fd. It does not start
when `pf_firstboot=` is its own cmdline token.

E-14 is not detected. This watchdog does not advertise `WDIOF_CARDRESET`,
`bootstatus` stays 0, and `CONFIG_WATCHDOG_SYSFS` is off. Opening the device
only to read `bootstatus` would arm it. No environment flag is treated as a
reset.

## Boot log

`image/initramfs/init` writes a timestamped line to a RAM spool
(`/tmp/pf-boot.log`) as soon as `/proc` and `/sys` are mounted. Each line has
a step and a result and is sanitized. The installer logs `/sys/block`, the
compatible string, the `ro` flags, and every MMC resolve attempt before it
gives up. It resolves the SD only when the node is under `1c0f000.mmc`, type
`SD`, on a `pixnbits,pf1007` device tree. It mounts that card's p1, p2, and
p4. A failed p1 or p2 mount is E-07. Firmware, log, and marker paths are
published only after both mounts succeed, and those directories are not
created on the RAM mountpoint when a mount fails. It never mounts the eMMC.

p4 is mounted `-t vfat` with a 20 s bound. The log records node presence
with `poll=0`, then `cmd=start` when that mount command begins and
`cmd=return` with the status and elapsed seconds when it returns. MMC
resolve attempts record elapsed time the same way. vfat and ext4 are built into the
kernel, so a missing module is not why a mount would fail. After the mount,
the installer writes `pf-probe.txt`, fsyncs it, and reads it back. The spool
is then appended to `PFREPORT/pf-boot.log` and to p2 `/log`. The first
persist of a boot writes one separator,
`=== boot id=<boot_id or none> up=<uptime s> n=<counter> ===`,
then this boot's spool. Later persists in that boot reuse that separator.
`id` is `/proc/sys/kernel/random/boot_id` when the file is readable, otherwise
`none`. The counter is one plus the separator lines already in the previous
file, and it stops at 9999. The replace stays atomic: copy to `.tmp`, fsync,
rename, fsync. `PF_BOOT_LOG_CAP` defaults to 262144 bytes. When the next file
would pass the cap, the current log is renamed once per boot to
`pf-boot.log.1` (that rename replaces any older `.1`) and the new file starts
from this boot's separator and spool. A spool that still does not fit keeps a
head and a tail with a `... truncated N bytes ...` line, and the stored file
stays within the cap plus 1 KiB. p2 `/log` uses the same rules on its own
previous file. `pf_trace_claim_success` matches
`step=firstboot-complete result=ok` only after the last separator.
Production
treats a directory as card state only when `/proc/mounts` lists it. Test
mode still accepts a regular directory. The success line is
written only once that p4 copy is in place. If the card is not there yet, the
spool stays in RAM and is copied when p4 is. A stuck block read can remain
stuck (`timeout` does not interrupt uninterruptible sleep); the held watchdog
fd is what prevents a reboot loop.

### UI events

The installer UI appends one line per screen, confirm-lock change, tap,
ignored tap, Yes hold, and decision:
`ui t=<ms> boot=<s> event=<name> key=value`.
`t` is monotonic milliseconds since the UI process started. `boot` is seconds
since boot. Characters outside `[A-Za-z0-9_=.:,/ -]` are dropped. The line is
written to stderr and, when `PF_TRACE_SPOOL` is set, to that RAM spool. The
first-boot shell passes `PF_TRACE_SPOOL` (default `/tmp/pf-boot.log`) into the
UI process, so the persist above carries the lines onto PFREPORT and p2. When `PF_UI_LOG_PERSIST` is
set, the same line is appended there. Persist and spool are `fsync`'d only
on `event=decision`. Each process caps persist and spool at 64 KiB (one
`event=log_capped` line, then only `event=decision` until a hard stop of
cap+4096). Repeated `click_ignored` lines are limited to 8 per 1000 ms and
64 per process; further taps are dropped and one
`event=click_ignored_suppressed` line is written per window. The shell sets
that path to `PFREPORT/pf-ui-events.log` only when the report directory is
accepted card state. Before each consent screen, a file already at 256 KiB
is renamed to `pf-ui-events.log.1` (one old copy). An ignored tap logs
`event=click_ignored` with `reason=arm_guard` during the 500 ms settle, or
`reason=locked` while confirm is still locked. The UI does not open a `/dev`
node for this log. Paths must be absolute, contain no `..`, start with an
allowlisted prefix (`/tmp/`, `/run/`, `/var/`, `/mnt/`, `/media/`,
`/report/`), and open `O_NOFOLLOW` as a regular file.

Per-file sync is the busybox `fsync` applet, or `busybox sync FILE` with no
`-f`. `sync -f` is `syncfs`.

## Dev console

`PF_DEV_CONSOLE=1` (make command line, confirmed) starts a root shell on
`ttyGS0`. That is a privileged console and needs CISO review before a dev
image is shared. Release builds leave the shell out. The dev-console init
is PID1. It traps SIGTERM, syncs, and runs `reboot -f`, because BusyBox
`reboot` without `-f` only signals PID1 and the kernel drops that signal
when no handler exists. The handler is generated only when
`PF_DEV_CONSOLE=1`. Release init does not get it. Installer progress is
still mirrored with a nonblocking write to `/dev/kmsg` and `/dev/ttyGS0`. A
missing gadget does not stall the boot.

## Error codes

| code | meaning |
|---|---|
| E-01 | no eMMC found |
| E-02 | eMMC is not the expected stock layout (no MBR, or no eGON) |
| E-03 | SD card too small (the screen shows the size needed); free space on the backup partition could not be measured |
| E-04 | card is not a fresh release card (layout differs) |
| E-05 | eMMC read error |
| E-06 | backup passes differ |
| E-07 | SD write error or card full; required p1, p2, or p4 mount failure; p3 mount failure on resume; unexpected installer exit |
| E-08 | stock system partition not found or not ext4 |
| E-09 | required Wi-Fi firmware missing |
| E-10 | eMMC not read-only (gate) |
| E-11 | touch variant (`ctp_name`) not found |
| E-12 | touch firmware extraction failed |
| E-13 | marker verification failed twice |
| E-14 | unsupported on this board (not shown) |
| E-15 | installer layout config error (missing, unreadable, or invalid MBR layout constants) |
| E-16 | device size unavailable (sysfs `class/block` size or `blockdev --getsize64`); SD sectors missing, nonnumeric, zero, or inconsistent |
| E-17 | backup partition node missing after the p3 MBR write |
| E-18 | backup partition format failed (mke2fs status or superblock check) |
| E-31 | touch did not start after load and reboot |
| E-32 | installed system could not load touch or Wi-Fi files from internal storage |
| E-20 | the backup check passed and this build cannot install yet |
| E-21 | the backup failed its check |
| E-22 | the backup is missing or incomplete |
| E-23..E-24 | named in [EMMC-UBOOT-CONTRACT.md](EMMC-UBOOT-CONTRACT.md) for the eMMC write; not implemented in this phase |

On any of these except E-32, the original software on the frame has not been changed.
`pf1007-report.txt` records the same code in `error=`, including E-18 when
the backup partition could not be formatted.
The error screen badge, the QR code (`&title=`), and `error=` in the report
use a stable subcode `E-NN.MM`. Numbers are never reused. Copy
`pf1007-report.txt` from the PFREPORT volume and open an install-failure
issue at github.com/PixnBits/pf1007-frame.

### Troubleshooting subcodes

| code | check |
|---|---|
| E-01.01 | no eMMC found |
| E-02.01 | stock layout |
| E-03.01 | SD card too small |
| E-04.01 | fresh release card |
| E-05.01 | eMMC read error |
| E-06.01 | backup passes differ |
| E-07.01 | SD write or card full |
| E-07.02 | unexpected exit |
| E-07.03 | required mount |
| E-08.01 | stock system partition |
| E-09.01 | Wi-Fi firmware missing |
| E-10.01 | eMMC not read-only |
| E-11.01 | touch variant |
| E-12.01 | touch firmware extraction |
| E-13.01 | marker verification |
| E-15.01 | layout config |
| E-16.01 | device size unavailable |
| E-17.01 | backup partition node |
| E-18.01 | backup partition format |
| E-20.01 | clock |
| E-20.02 | preflight-cheap |
| E-20.03 | full-verify |
| E-20.04 | verify cap |
| E-20.05 | boot0 mode |
| E-20.06 | boot0.gz |
| E-20.07 | identity |
| E-20.08 | layout |
| E-20.09 | rw release |
| E-20.10 | release files |
| E-20.11 | boot0 pin |
| E-20.12 | uboot size |
| E-20.13 | firmware |
| E-20.14 | size |
| E-20.15 | geometry |
| E-20.16 | env |
| E-21.01 | backup check |
| E-21.02 | mke2fs |
| E-21.03 | size |
| E-21.04 | zero |
| E-21.05 | staged image |
| E-21.06 | p1 |
| E-21.07 | p2 |
| E-21.08 | head |
| E-22.01 | backup missing |
| E-22.02 | readback |
| E-23.01 | boot0 proof |
| E-23.02 | boot0 pin |
| E-23.03 | boot0 flag |
| E-23.04 | boot0 readback |
| E-23.05 | sd env unverified |
| E-23.06 | boot0 request |
| E-23.07 | boot0 step |
| E-31.01 | touch did not start |
| E-32.01 | firmware directory missing |
| E-32.02 | storage could not be opened |
| E-32.03 | Wi-Fi file missing |
| E-32.04 | touch screen file missing |
| E-32.05 | path not a normal file |
| E-32.06 | file not expected |
| E-32.07 | firmware copy |
| E-32.08 | firmware hash mismatch |
| E-32.09 | firmware check |
| E-32.10 | touch screen did not start |

E-32 is later. The frame is already running from internal storage, the card
is out, and the touch or Wi-Fi files on that storage could not be loaded.
The screen stays up and the normal UI does not start. Leave the frame as it
is. The load path and the on-frame checklist are in
[FRESH-INSTALL.md](FRESH-INSTALL.md).

## Running the tests from a fresh clone

`make test` includes `tests/installer/test_mkfs_busybox.sh` and
`tests/installer/test_debugfs_host.sh`. Those read the pinned busybox and
e2fsprogs tarballs. If `PF_SRC_CACHE` is set and the file is in that
directory, the test uses it. Otherwise it uses `out/src-cache`. It does not
download. A missing tarball fails the test. `image/fetch.sh` is the step that
fills `PF_SRC_CACHE` (default `out/src-cache`). `test_mkfs_busybox.sh` also
fails when the pinned image-build container is not already present.

`tools/check_repro.sh image` and `tools/check_repro.sh wifi` use the same
cache (`PF_SRC_CACHE`, default `out/src-cache`). The wifi mode runs
`image/fetch.sh` before the two builds. The image mode runs `make image-boot`
and does not fetch. `make frame-repro` is `tools/check_repro.sh` with no mode.
That mode does not read `PF_SRC_CACHE`. None of these repro checks are part
of `make test`.

## See also

- [EMMC-UBOOT-CONTRACT.md](EMMC-UBOOT-CONTRACT.md) — design for issue #64. This tree does not write the eMMC.
- [UPDATES.md](UPDATES.md) — slot boot and the eMMC environment the update path already uses.
- [SIGNING.md](SIGNING.md) — update manifests. Signing does not cover the physical SD boot path, and this tree does not program eFuses.
