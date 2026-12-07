# SD env location measurement

**This runs only when the owner has given an explicit yes for that specific frame test.** No agent runs it. It is read-only. It does not use a serial console, adb, fastboot, a block device, or eFuses.

The owner ran this measurement on a frame on 2026-12-01. The verification record is committed. The procedure below is what that measurement followed. A later measurement uses the same procedure. A non-zero result does not replace the committed record.

## What it does

`tools/frame/measure-sd-env.sh` reads one directory. That directory is the FAT report partition (MBR partition 4, PFREPORT), mounted read-only, or a file tree that stands in for it. The script lists the names and sizes in that directory only. It looks for `uboot.env` and any other `*.env` file in that same directory.

For each env file it reports:

- the file size
- whether the first 4 bytes are a little-endian CRC32 of the remaining bytes
- whether the size is `0x10000` (65536)
- whether the data after the CRC is NUL-separated `KEY=VALUE` pairs ending in a double NUL

It prints every variable name. It prints values only for `bootcmd`, `boot_slot`, `bootcount`, `upgrade_available`, `rollback`, `pf_emmc_boot0`, and `bootdelay`. A name containing `pass`, `key`, or `secret` is printed as a name only.

The script refuses a path under `/dev`, `/proc`, or `/sys`, a symlink, a block or character device, and a directory whose path looks like a disk node (`mmcblk*`, `nvme*`, `sdX`, `loopN`). It does not follow a symlink. It does not mount or unmount. It does not write. It does not run `mmc`, `dd`, `fw_printenv`, or `fw_setenv`. It is safe on a read-only mount.

The last line of a report is one of:

```text
RESULT sd-env-location=<path> size=<n> crc=ok|bad name=uboot.env
RESULT unmeasured <reason>
```

Exit 0 means `uboot.env` was found, the size is 65536, the CRC matches, and the pairs parse. Anything else exits non-zero. A bad CRC still prints the `sd-env-location` line with `crc=bad` and exits non-zero. A refused or missing path prints `RESULT unmeasured`.

## How the owner runs it

1. The owner gives an explicit yes for this measurement on this frame. Until that yes, nobody runs the script against the frame.
2. The owner mounts the installer card's FAT report partition (p4, PFREPORT) read-only, at a directory the owner chooses. This repository does not name the block device, and an agent does not mount the card or open the device.
3. The owner runs, with that directory as the argument (the directory itself, not a symlink):

```text
tools/frame/measure-sd-env.sh /that/directory
```

4. The owner reads the trailing `RESULT` line and keeps the whole report with the frame notes.
5. If the script exits non-zero, or the line is `RESULT unmeasured`, that run did not confirm the location. Do not invent a record.

## Record: what was committed

The owner measured a frame on 2026-12-01 between 9:54 and 9:56 PM America/Phoenix (MST). The installer SD card booted the #103 image:

- build `PF_BUILD_SHA` `64547447e945b8293e88ee608584e0201e1c50b0`
- tree identical to main `0687c84ebacefbf475b7cc52387e6667e1a2de4c`
- `SOURCE_DATE_EPOCH=1796118592`
- `PF_EMMC_TARGET=install`
- `PF_EMMC_BOOT0=uboot`

The SD FAT report partition (p4, PFREPORT) was mounted at `/report` on the frame (vfat). It held `uboot.env` of 65536 bytes. The sha256 of that file is `357b4f73751f1664a8b61ebefebb8b1cd0bc226859ac134de8eb7d428bdb23e8`, which matches the packed p4 env from the #103 image build.

The file was copied off the frame into a stand-in directory (a read-only pull). On the host, `tools/frame/measure-sd-env.sh` was run against that stand-in. It exited 0 and printed:

```text
RESULT sd-env-location=<standin>/uboot.env size=65536 crc=ok name=uboot.env
```

eMMC sysfs ro flags were 1 for the user area, boot0, and boot1. Nothing was written to the frame. The measurement did not run `fw_setenv` or `saveenv`.

Evidence stays with the owner's frame logs: the owner's sd-env-measure/boot2 log directory, `RESULT.txt`, and the measurement notes.

The committed regular file `image/installer/lib/sd-env.verified` (mode 644) is these four lines and no others:

```text
name=uboot.env
size=65536
crc=ok
measured_by=owner
```

`name` and `size` match that RESULT line and `image/installer/lib/sd-fw_env.config`. `gen.sh` packs the record to `/usr/lib/pf1007/sd-env.verified`. `image/initramfs/list.txt.in` does not name the record. It does pack `sd-fw_env.config` at `/usr/lib/pf1007/installer/lib/sd-fw_env.config`. `pf_emmc_arming_allowed` is true when this record verifies and the boot0 pin matches. See [EMMC-ARMING.md](EMMC-ARMING.md). `tools/emmc-arming-status.sh` on a packed initramfs from this tree prints `ARMING_DANGEROUS=1`.

The record states this location was observed through a stand-in copy of the frame's p4 file. The U-Boot-side load of that file during boot is still not independently captured. A U-Boot UART log of the FAT load was not available.

The measurement command does not write the record. A later good report is still the only reason to replace these four lines, and only the owner does that.

## What a good report does not mean

The script does not set the one-shot flag. It does not write `uboot.env`. It does not show that the frame boots, that the BROM prefers the card, or that a later install may write internal storage. Those stay untested until a separate frame test the owner has explicitly allowed. The runtime SD-boot proof is a separate check (`docs/EMMC-UBOOT-CONTRACT.md`). A `brom-sd-first` file is not that proof. The installer boot still loads the read-only DTB. The kernel can open the main user area for the rest of that boot only through the one-way release in `docs/EMMC-ARMING.md`.
