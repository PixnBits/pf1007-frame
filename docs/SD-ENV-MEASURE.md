# SD env location measurement

**This runs only when the owner has given an explicit yes for that specific frame test.** No agent runs it. It is read-only. It does not use a serial console, adb, fastboot, a block device, or eFuses. The SD env location is unmeasured until the owner does this and keeps the report. Arming stays blocked until the owner commits the verification record described below.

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

## How the owner runs it on a frame later

1. The owner gives an explicit yes for this measurement on this frame. Until that yes, nobody runs the script against the frame.
2. The owner mounts the installer card's FAT report partition (p4, PFREPORT) read-only, at a directory the owner chooses. This repository does not name the block device, and an agent does not mount the card or open the device.
3. The owner runs, with that directory as the argument (the directory itself, not a symlink):

```text
tools/frame/measure-sd-env.sh /that/directory
```

4. The owner reads the trailing `RESULT` line and keeps the whole report with the frame notes.
5. If the script exits non-zero, or the line is `RESULT unmeasured`, the location is still unmeasured. Do not invent a record.

## What a human does after a good report

Only the owner does this, and only when the trailing line is exactly a found file with `size=65536`, `crc=ok`, and `name=uboot.env`.

Commit a new regular file `image/installer/lib/sd-env.verified` with these four lines and no others:

```text
name=uboot.env
size=65536
crc=ok
measured_by=owner
```

`name` and `size` must match that RESULT line and `image/installer/lib/sd-fw_env.config`. `gen.sh` packs the file to `/usr/lib/pf1007/sd-env.verified` only after it exists in the tree. This tree does not contain it, so the installer initramfs does not contain it, and `pf_emmc_arming_allowed` stays false. Step 7 of the install fails closed with E-23 `sd env unverified` before any one-shot request. Arming also requires the boot0 pin to match; see [EMMC-ARMING.md](EMMC-ARMING.md). `tools/emmc-arming-status.sh` prints `ARMING_DANGEROUS=1` only after that commit. Do not invent the record.

That commit is a later change. It is not part of the measurement command, and the measurement command does not write the file.

## What a good report does not mean

The script does not set the one-shot flag. It does not write `uboot.env`. It does not show that the frame boots, that the BROM prefers the card, or that a later install may write internal storage. Those stay untested until a separate frame test the owner has explicitly allowed. There is still no production writer for the `brom-sd-first` proof marker. Production user-area write stays refused until that producer exists or the mode is skip.
