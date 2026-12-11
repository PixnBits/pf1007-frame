# eMMC install

This is the public write-up for installing our system onto the eMMC user
area and leaving the SD card as recovery. Layout B is the one in force.
No unit serial, no CID, and no key material belong here. The offsets below
are the documented unit layout. A running install reads the live disk size
from sysfs.

Production user-area writes require `pf_emmc_arming_allowed` (SD env
record and boot0 pin), the runtime SD-boot proof (or skip mode), and the
identified eMMC user-area node (`/dev/$PF_EMMC_NAME`, `mmcblkN`). The
record is committed, and arming is true when the pin matches. The proof
is this boot's command line (`pf_uboot_bootdev=0` and
`pf_uboot_script=mmc:0`, one of each), the SD disk on `1c0f000.mmc`,
and p1 of that disk mounted at `/boot`. A `brom-sd-first` file is not
proof. The installer boot still loads the read-only DTB. The kernel
can open the main user area for the rest of that boot only through the
one-way release in [EMMC-ARMING.md](EMMC-ARMING.md).

The test path runs when `PF_INSTALLER_TEST=1` and `PF_EMMC_NODE` is a
regular file that is not a symlink, not under `/dev`, and not named like
`mmcblk`. `make test` cannot reach a real eMMC. A frame write needs the
owner's explicit yes for that frame and that run. This tree does not
perform that write.

`PF_EMMC_TARGET` defaults to `install`. `wipe` is still refused by the
first-boot allowlist. Write helpers live in `image/installer/lib/emmc-write.sh`
so a later wipe can reuse them.

## Layout B

eMMC p1 is ext4, label `PFBOOT`, type `0x83`, start sector 32768 (16 MiB),
256 MiB. It holds:

- `slot-a/` and `slot-b/`. Each slot has `zImage`,
  `sun8i-a33-pf1007-emmc.dtb`, `uInitrd`, `SHA256SUMS`, and `COMPLETE`.
- shared `boot.scr`, `VERSION`, and `firmware/`
- `uInitrd.prev` at the p1 root

The SD image stages `sun8i-a33-pf1007-emmc.dtb` on card `p1` for that payload.

`firmware/` is copied from the SD card's `p1/firmware/` and the hash is
checked. The update path does not write `firmware/`. `boot.scr` is shared
and changes only through the recovery card. After the card is removed, each
boot from internal storage loads that directory before the product UI. A
missing directory or a hash mismatch stops on E-32 and does not start the
UI. See [FRESH-INSTALL.md](FRESH-INSTALL.md).

U-Boot env `boot_slot` selects the slot. `bootcount`, `bootlimit=3`,
`upgrade_available`, and `altbootcmd` flip to the other slot on fallback.
That bootcount fallback is the `.prev` fallback. It is not a return to a
single set of files.

eMMC p2 is ext4, label `PFDATA`, type `0x83`, from sector 557056 to the
end. The installer seeds empty `/data` (`config/.keep` and `photos/.keep`).
It does not copy Wi-Fi settings or other secrets from the card. The running
system bind-mounts `/config` from `/data/config`.

The MBR disk id is `0x50f1007e`. That is not the SD card id `0x50f10071`.
The SD p1/p2 layout is unchanged.

The user area at 8 KiB holds the eMMC U-Boot image (eGON SPL, U-Boot proper
at 40 KiB). The environment is two copies, at `0xF0000` and `0xF8000`, each
`0x8000`, in the user area. The rest of the 16 MiB head is zeros. The
built-in default `bootcmd` loads only the eMMC p1 script
(`image/uboot/emmc-bootcmd.txt`). A `bootcmd` stored in this environment
is rejected on import (`CONFIG_ENV_WRITEABLE_LIST`). That is proven by
reading the pinned U-Boot source. It is not proven on a frame.

## boot0 option A

`PF_EMMC_BOOT0` defaults to `uboot` and is written to BUILDINFO. The same
image is placed in the user area at 8 KiB by Linux, last among the
user-area writes, and at offset 0 of hardware boot0 by the SD one-shot
(`mmc write` of `ceil(filesize/512)` blocks; the tail of the last sector
is zero and the rest of the node is left as it was). Hardware boot0 is
written only by that step in
`image/boot/boot.cmd`. Linux does not write `mmcblk*boot0`, boot1, RPMB,
`force_ro`, or EXT_CSD.
There is no `linux` value. `skip` does nothing and is for development and
tests. Missing the BROM SD-before-eMMC proof means no boot0 write.

`image/boot/boot-emmc.cmd` does not contain that one-shot. It counts trials
and selects the slot. `CONFIG_BOOTCOUNT_LIMIT` stays off so a boot is not
counted twice.

## Write order

Markers live in SD `p1/firstboot/install.*`. Each step records a sha256.
The screen shows `progress install N name`. A write is retried at most
once inside the dd helper, and not again in the same boot.

1. Full `target_preflight` in this boot, plus the extra checks: eMMC
   identity against the manifest, stock or our partial-install layout,
   `boot0.bin.gz` present and fully verified, live user-area bytes equal
   to `emmc_bytes` when that key is present and otherwise equal to
   `raw_bytes`, and the wall-clock cap. No write. Markers, including
   `backup.done`, do not replace this check. The later-boot mtime shortcut
   is not used. A background backup-check result is not a precondition.
   Failure is E-20 and must not write. Consent-time E-21 and E-22 stay as
   they are. This preflight runs once per boot.
2. Stage `head16m.img`, `boot0.bin`, `boot0.sha256`, and `SHA256SUMS` on
   `p1/install/`. `pfboot.ext4.img` and `pfdata.ext4.img` stay in the work
   directory. This step does not change the eMMC. A failed copy is E-21.05
   before the step is marked done.
3. Do not run the full preflight a second time in this boot. Zero user
   area 0–16 MiB first, then 16 MiB to the end. Try
   `blkdiscard -z`, then `dd`. A stop after this zero and before step 5
   leaves no eGON at 8 KiB.
4. Write p1. Build `PFDATA` with `mke2fs` as a file and write that file.
   Seed `/data`.
5. Write the first 16 MiB last (MBR, U-Boot at 8 KiB, environment).
6. Read back and compare the sha256 of every written region. A mismatch
   is E-22. Stop. No later step.
7. Boot0 step. `uboot` is option A: Linux re-verifies the staged image
   against both pins. The SD env verification record is committed
   (`image/installer/lib/sd-env.verified`) from the frame measurement in
   `docs/SD-ENV-MEASURE.md`. Step 7 fails closed with E-23
   `sd env unverified` before any one-shot request, marker, or reboot
   when that record does not verify. There is no production writer for
   the one-shot flag. When the record and the matching boot0 pin allow
   it, the request sets the one-shot variable pf_emmc_boot0 to the value
   1 in the SD FAT env file (`p4/uboot.env` on PFREPORT, from
   `image/uboot/sd.config`). That location was observed through a
   stand-in copy of the frame's p4 file. A U-Boot UART log of the FAT
   load was not available. The request records `install.boot0.req` and
   reboots. On resume it checks the flag is cleared and reads hardware
   boot0 back. The runtime SD-boot proof still gates the step. A
   `brom-sd-first` file is not that proof. `skip` does nothing to
   boot0. Failure is E-23. Linux does not write boot0 to finish the
   step. Production `pf_emmc_user_path` calls `pf_emmc_arming_allowed`
   (record and pin) and also requires the proof (or skip mode) and the
   identified user-area node. The installer boot still loads the
   read-only DTB. The kernel can open the main user area for the rest
   of that boot only through the one-way release in
   [EMMC-ARMING.md](EMMC-ARMING.md).
8. `install.done`, then the remove-the-card screen.

On a later boot with `install.done`, the SD card is the recovery card.
Reinstall only after the same three-second hold. There is no automatic
write. The screen says to remove the card to start from internal storage.

E-24 means a previous boot stopped inside a step. The installer resumes
from the markers. It does not start over past a finished step.

A failure before any user-area write (preflight, clock, verify cap,
boot0 mode, boot0.gz, identity, layout) says eMMC unchanged and does not
use the partly-changed sentence. After a user-area write has started,
E-20 through E-23 use: the internal storage was partly changed; the
frame still starts from this card; the backup on the card is safe; leave
the card in and report. The unchanged sentence is used only when every
writer try that ran failed before `write()`, or failed at `write` with
errno 1, 13, or 30 (`EPERM`, `EACCES`, or `EROFS`) and accepted zero
bytes, and none succeeded. Before `write()` means the writer stopped at
`args`, `path`, `open`, `fstat`, `devino`, `rdev`, `statfs`, `size`,
`range`, `seek`, `input`, or `memory`. A write with any other errno, a
read, an fsync, a close, an unknown stage, a line that does not parse,
a try with no byte count, or any accepted write, stays on the
partly-changed sentence. A user-area step marker that was already on
the card when this boot began that step also stays on the
partly-changed sentence: the byte count is only this process, and an
earlier boot may have written. The same report sanitizer applies. The report
records which preflight sub-check failed as `why=`. The badge, the QR
code, and `error=` in the report use a stable subcode (`E-20.04` for
verify cap, `E-20.07` for identity). The full table is in
[FIRST-BOOT.md](FIRST-BOOT.md).

## What stays open

Whether this unit's BROM boots hardware boot0 before the user area at
8 KiB, and whether one write retry is enough after real SDR errors, are
still open. The eMMC U-Boot has no SD or network fallback. Recovery is
the SD card winning in the BROM, the same order as before. The built-in
`bootcmd` is the line in `image/uboot/emmc-bootcmd.txt`. A stored
`bootcmd` is rejected on import (`CONFIG_ENV_WRITEABLE_LIST`, source
reading). Frame test of that import is still open. The SD FAT env file
used to request the one-shot was observed through a stand-in copy of
the frame's p4 file (`docs/SD-ENV-MEASURE.md`). The verification record
is committed. `tools/emmc-arming-status.sh` prints `ARMING_DANGEROUS=1`
on a packed initramfs from this tree. A U-Boot UART log of the FAT load was not available.
The runtime SD-boot proof is implemented. A marker file is not proof.
The read-only DTB still blocks an eMMC write, and there is no production
writer for the one-shot flag. Frame
test of option A is still open.
`CONFIG_ENV_MMC_DEVICE_INDEX` is 1 (eMMC = U-Boot mmc 1 = Linux mmcblk2).
The eMMC SPL must end at or before `0x5e00`, the same SRAM limit as the
SD build, and the eGON length must stay at or before `0x8000` so SPL ends
before U-Boot proper at 40 KiB. `make image-uboot` applies
`image/uboot/emmc.config`. `image/uboot/check-emmc-config.sh` checks the
produced `.config`. `image/uboot/check-emmc-env.sh` checks the compiled
default environment. `image/uboot/check-emmc-spl.py` checks the eGON
checksum, the `0x2000` length alignment, and the `0xff` pad through
`0x8000`.
