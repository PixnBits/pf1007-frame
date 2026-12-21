# Fresh install

A fresh eMMC install has touch and Wi-Fi files on internal storage and an
empty `/data`. After the card is removed, the frame loads those files, shows
a message if that fails, and otherwise walks through first-run Wi-Fi setup
and a photo fetch.

This tree does not write the eMMC. A frame run needs Nick’s explicit yes for
that frame and that run. Do not put a unit serial, a CID, a key, a password,
a PSK, or a MAC address in a log or in a report.

## Load path

`image/boot/boot-emmc.cmd` sets `pf_stay`, `pf_standalone`, and
`pf_boot=mmc2`. Init selects the disk under `1c11000.mmc`, exports
`PF_DATA_DISK`, and runs `/usr/lib/pf1007/pf-firmware-load.sh` before
`pf-standalone.sh`.

The helper mounts that disk’s p1 read-only at `/run/pf-firmware` and reads
`firmware/`. It stops, copies nothing, and does not load a module when any
of these are true: the disk or the mount fails, `firmware/` is missing or
not a real directory, a required Wi-Fi file is missing, `silead/gsl_m86_hd.fw`
is missing, `check-firmware.sh` reports an unknown hash or exits non-zero, a
path to copy is not a normal file, or the copy fails. A symlink is refused
and not followed. `regulatory.db` and `regulatory.db.p7s` are left in place.

On success it copies the normal files into `/lib/firmware` (keeping
`silead/`), loads `silead.ko`, and waits for the touch device. It does not
load the Wi-Fi modules and it does not reboot. Init then starts
`pf-standalone.sh`, which loads `aic8800` after the files are already in
`/lib/firmware`. `pf-standalone.sh` still creates `photo_dir` when it is
missing. It does not create `prefs.txt`. With no prefs file the UI default
is `setup_done=0`, so first-run setup runs. An SD demo image from
`image/mk-sd-image.sh` still seeds `setup_done=1`.

`pf_stay` and the pid1 sleep loop are unchanged.

## E-32

The screen says the touch or Wi-Fi files on the frame’s internal storage
could not be loaded. Leave the frame as it is and report this. The installer
card can start it. It does not say that nothing on the frame was changed.
The normal UI does not start. There is no automatic reboot. The SD card is
recovery.

The short reason depends on the case: the firmware directory is missing, a
file does not match, a required Wi-Fi file is missing, the touch file is
missing, or the touch screen did not start. A mismatched sha256 may be
written to `/tmp/firmware-load.log`. It is not on the screen.

Host tests cover a missing directory and a hash mismatch. The on-frame step
below is confirmation. It is not a reason to rewrite the eMMC from this
document.

First-boot codes E-09, E-12, and E-31 belong to the installer card. They do
not run on this path. See [FIRST-BOOT.md](FIRST-BOOT.md),
[EMMC-INSTALL.md](EMMC-INSTALL.md), and [FIRMWARE.md](FIRMWARE.md).

## Acceptance checklist

1. Preconditions. The eMMC was installed by the #64 installer from a
   release-style card. That card had no Wi-Fi seed and no `PF_FIRMWARE_DIR`.
   Confirm that before powering the frame for this run.
2. Remove the SD card. Power-cycle. No USB console. No network config
   already saved. `/data` is empty apart from the installer’s
   `config/.keep` and `photos/.keep`.
3. First paint. A visible UI comes up. It is not a black or dead screen.
   Record the time from power-on to that first paint.
4. Touch works. The touch firmware was loaded from eMMC `p1/firmware/`.
5. The Wi-Fi interface appears. The aic8800 firmware came from that same
   directory.
6. `/data` is eMMC p2 (`mmcblk2p2`). It is not the SD card and not a RAM
   tmpfs.
7. Join a real network with the on-screen keyboard only. The test password
   is temporary. Do not type it on a serial console, do not paste it via
   stdin, and do not place it in a file on the frame as a bypass. Do not
   write the password, a PSK, a secret, or a MAC address into any log or
   report.
8. The saved network survives one reboot. The card stays out. The console
   stays disconnected.
9. Add the agreed photo source (Synology) and confirm photos are fetched
   and shown. Record the time to Wi-Fi join and the time to the first
   photo. Nick chooses the network and the source at the run. Do not
   hard-code an SSID, a password, or a host in this checklist.
10. Optional failure check, only if Nick agrees for that run. With a
    prepared missing or hash-mismatched `p1/firmware` (not an ad-hoc eMMC
    write from this document), the frame shows the E-32 message and does
    not start the normal UI. Host tests already cover this. The on-frame
    step is confirmation, not a requirement to brick a unit.

## Open questions

A missing touch file shows E-32 and stays. There is no automatic restart
onto a recovery path. The SD card is recovery.

The network and the photo source are Nick’s choice at the run.
