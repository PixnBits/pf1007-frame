# First boot

A release SD card backs up the stock eMMC (read only), extracts Wi-Fi and
touch firmware onto `p1/firmware/`, loads touch, and asks whether to install
PF1007. The eMMC is never written in this phase. The install step is a later
issue.

## Flow

1. Flash the release image and power on with the card inserted.
2. While `firstboot/.present` exists, U-Boot loads `sun8i-a33-pf1007-installer-ro.dtb` and sets `pf_firstboot=auto`. `firmware.done` does not change the DTB. Without `.present`, U-Boot loads `blindAM.dtb` and sets `pf_standalone`.
3. The installer identifies the SD (`1c0f000.mmc`) and eMMC (`1c11000.mmc`),
   waiting up to 15 s (`PF_MMC_WAIT_S`) for mmc probe, and mounts PFREPORT
   (SD p4) before the eMMC resolve so an E-01 still lands on the card. It
   checks that every eMMC block node is `ro=1`, adds `PFBACKUP` (p3) on a
   fresh card, reads the eMMC twice, and stores a gzip of the user area plus
   boot0, boot1, and ext_csd. boot0 and boot1 are backed up as block devices.
   On a later boot, p3 is mounted at `/backup`. A missing mountpoint directory
   does not reformat p3; a mount failure is E-07.
4. Firmware is copied from the SD p3 backup (`emmc-user.img.gz`) to
   `p1/firmware/`. An unknown hash prints a warning and continues. Wi-Fi is
   not started. `PF_EMMC_TARGET` must be `install` (default) or `none`.
5. Touch firmware is installed and `silead.ko` is loaded. One automatic reboot
   is allowed if the input device is missing.
6. Consent: Next, then Install (hold 3 s) or Not now. Install is not available
   in this build. Not now writes `decision=notnow` and asks again next boot.

## Card layout

MBR label-id `0x50f10071` (bytes at 440–443: `71 00 f1 50`, checked as
`7100f150`):

| part | range | fs | label |
|---|---|---|---|
| p1 | 1–65 MiB | ext2 | PFBOOT |
| p2 | 65–1089 MiB | ext4 | PFDATA |
| p4 | 1089–1121 MiB | FAT16 | PFREPORT |
| p3 | 1121 MiB–end | ext4 | PFBACKUP (created on first boot) |

## Reading the backup on Linux

The backup is `PFBACKUP/emmc-user.img.gz`, a gzip of the raw eMMC user area.

```
zcat emmc-user.img.gz | dd of=restore.img bs=4M
```

`MANIFEST.txt` lists sha256, size, and name for each backup file.
`backup.done` is the sha256 of that manifest.

## Privacy

The p3 backup is a full eMMC dump. It stays on the SD card and must never be uploaded.
It contains the original system, which may include saved Wi-Fi
passwords and account data. Anyone with the card can read it. Keep the card
safe. The installer has no upload path. The report and the install-failure
issue must never include the backup. Copy only `pf1007-report.txt`. That file
is sanitized (MAC, CID/serial, secret key=value, and UDISK names are masked).

## Error codes

| code | meaning |
|---|---|
| E-01 | no eMMC found |
| E-02 | eMMC is not the expected stock layout (no MBR, or no eGON) |
| E-03 | SD card too small (the screen shows the size needed) |
| E-04 | card is not a fresh release card (layout differs) |
| E-05 | eMMC read error |
| E-06 | backup passes differ |
| E-07 | SD write error or card full; p3 mount failure on resume; unexpected installer exit |
| E-08 | stock system partition not found or not ext4 |
| E-09 | required Wi-Fi firmware missing |
| E-10 | eMMC not read-only (gate) |
| E-11 | touch variant (`ctp_name`) not found |
| E-12 | touch firmware extraction failed |
| E-13 | marker verification failed twice |
| E-14 | repeated watchdog resets |
| E-31 | touch did not start after load and reboot |
| E-2x | reserved for the eMMC install |

On any of these, the original software on the frame has not been changed.
Copy `pf1007-report.txt` from the PFREPORT volume and open an install-failure
issue at github.com/PixnBits/pf1007-frame.
