# eMMC and U-Boot contract (#64)

This document is the contract between the installer (Linux), the U-Boot
"emmc" variant, `image/boot/boot-emmc.cmd`, and the update path, for
issue #64.

The file-backed install writes a regular file when `PF_INSTALLER_TEST=1`
and `PF_EMMC_NODE` is that file. A block device, `/dev/mmcblk*`, hardware
boot0 from Linux, boot1, RPMB, EXT_CSD, and eFuses stay refused. `make test`
cannot reach a real eMMC write. A frame test that writes the eMMC needs the
owner's explicit yes for that frame and that run. That frame write is not
what this tree runs.

The update path that already exists (slot files, `fw_setenv`,
`image/boot/boot-emmc.cmd`) is host-tested. It has not been frame-tested
on an eMMC, because the install that would put it there is #64. See
[UPDATES.md](UPDATES.md) and [SIGNING.md](SIGNING.md).

## 1 Scope and non-goals

In scope for #64, later, with the owner's yes:

- Install our system onto the eMMC user area and keep SD boot for recovery.
- One U-Boot "emmc" variant, the same DRAM and device tree as the SD U-Boot.
- Option A for hardware boot0: `PF_EMMC_BOOT0=uboot` (default) or `skip`.
- The error screen and codes E-20 through E-24.
- File-backed tests under `tests/emmc/`. Those tests must not open a real
  block device.

Non-goals, including for #64:

- Linux writes the eMMC user area only through the file-backed gate. It
  does not write a block device, hardware boot0, boot1, RPMB, EXT_CSD, or
  eFuses. There is no `linux` value of `PF_EMMC_BOOT0` and no Linux path
  that writes boot0.
- No vendor firmware bytes, no signing keys, and no eFuse or SID operation.
  [SIGNING.md](SIGNING.md) records that no release private key is created
  by this repository, by CI, or on a frame. The shipped
  `update-pub.pem` holds the pinned public key set. Signing covers the update manifest,
  not a physical SD boot.
- Restore-to-stock from the backup is a later issue.
- The signed raw-FIT layout (a later reinstall from the recovery card) is
  not this layout. [UPDATES.md](UPDATES.md) is the layout the update path
  uses: 256 MiB boot partition, slot directories, text manifest.
- Repartitioning, EXT_CSD changes, and fastboot or UMS are out of scope.
- Nothing here migrates Wi-Fi settings or secrets from the card. After
  install, `/config` and `/data` live on eMMC p2 and start empty.

## 2 Boot chain and who reads what

| stage | what it reads | what it does not trust |
|---|---|---|
| BROM (mask ROM) | SD at 8 KiB, then eMMC at 8 KiB | nothing we can change; eFuses stay untouched |
| SPL and U-Boot, emmc variant | eMMC user area at 8 KiB (SPL) and at 40 KiB (U-Boot proper); env at the offsets in section 4 | an environment value that fails the checks in section 4 |
| `boot-emmc.cmd` (installed later as the eMMC `boot.scr`) | the eMMC environment, then `/slot-${boot_slot}/` on that same boot partition | `bootlimit`, `altbootcmd`, and `pf_try` from Linux or from an SD card; see section 4 |
| kernel and initrd | `zImage`, `sun8i-a33-pf1007-emmc.dtb`, `uInitrd` loaded by the script; command line `pf_boot=mmc2`, `pf_slot`, `pf_try`, and `pf_rollback` when set | a slot directory with no `COMPLETE` file |

Order:

1. The BROM tries an SD card at 8 KiB before the eMMC at 8 KiB. That order
   was checked on one unit. The BROM is mask ROM, so this tree cannot
   change it. While a card that contains our SPL is inserted, the frame
   boots the card, not the eMMC.
2. Today's SD script is `image/boot/boot.cmd`. With `firstboot/.present` it
   loads `sun8i-a33-pf1007-installer-ro.dtb` and sets `pf_firstboot=auto`.
   Otherwise it loads `blindAM.dtb` and sets `pf_standalone`. It does not
   select an eMMC slot. The firstboot branch also appends
   `pf_uboot_bootdev` and `pf_uboot_script` to that bootargs line. The
   standalone branch does not. U-Boot writes no environment for this.
3. `image/boot/boot-emmc.cmd` is the eMMC slot script. It is not copied
   onto the SD boot partition. The image build compiles it to
   `out/image/boot-emmc.scr` and ships the source at
   `/usr/share/pfboot/boot-emmc.cmd` in the initramfs. Installing that
   script as the eMMC `boot.scr` is #64.
4. The script loads the three slot files only when
   `/slot-${boot_slot}/COMPLETE` exists. Otherwise it switches to the other
   slot in RAM, does not save, and sets `pf_try=fallback`. The load uses
   `${devtype} ${devnum}:${distro_bootpart}`. The built-in eMMC `bootcmd`
   sets those to `mmc`, `1`, and `1`, then loads and sources only
   `/boot.scr` on that partition (`image/uboot/emmc-bootcmd.txt`). If that
   load fails, or the script fails, nothing else runs. There is no SD,
   USB, PXE, DHCP, TFTP, or FEL fallback in this U-Boot. Recovery is an
   SD card that wins in the BROM (item 1). The script does not try an SD
   `boot.scr`.
5. The kernel command line is the SD standalone line plus
   `pf_boot=mmc2 pf_slot=<slot> pf_try=<value>`, and `pf_rollback=1` when
   `rollback=1`. `pf_boot=mmc2` is a fixed token.

### SD-boot proof

Evidence the installer uses, all of it required:

- `pf_uboot_bootdev` is U-Boot's `mmc_bootdev`. `misc_init_r` sets it
  from the boot header the BROM left in SRAM. The value is 0 when that
  header says MMC0 (the SD slot) and 1 when it says MMC2 (the eMMC).
  FEL sets `fel_booted` and leaves `mmc_bootdev` unset. `initr_env`
  runs before `misc_init_r`. A stored environment cannot set
  `mmc_bootdev`: the SD build imports only `pf_emmc_boot0`.
- `pf_uboot_script` is `devtype:devnum` for the device the distro boot
  script was loaded from. U-Boot mmc 0 is the SD host `1c0f000.mmc`.
  U-Boot mmc 1 is the eMMC host `1c11000.mmc`.
- The SD `boot.cmd` passes both as bootargs on the firstboot branch
  only. Linux then requires exactly one `pf_uboot_bootdev=` token whose
  value is `0`, and exactly one `pf_uboot_script=` token whose value is
  `mmc:0`. Missing, empty, `1`, `00`, `0x0`, any other value, or a
  duplicate token is not proof.
- The identified SD disk name matches `mmcblkN` (one or two digits).
  Its sysfs type is `SD`. The device link's canonical path contains
  `1c0f000.mmc` and does not contain `1c11000.mmc` or `1c10000.mmc`.
  When the eMMC name is set, it must differ from the SD name.
- `/proc/mounts` lists `${PF_SD_DEV}p1` mounted at the installer's p1
  (`/boot` on the device). Production `PF_SD_DEV` is `/dev/$PF_SD_NAME`.

A `p1/firstboot/brom-sd-first` file is not read. It is not proof, alone
or combined with the tokens.

What this proves: this boot's SPL was loaded by the BROM from the SD
slot (MMC0), the boot script came from mmc 0, and the installer's p1
is on the SD host.

What this does not prove: that the BROM prefers the SD over the eMMC on
every boot, or after boot0 or user-area contents change (still the
one-unit observation in item 1); that the card stays inserted for the
next boot; the integrity of `boot.scr` or `uInitrd` (anyone who can
edit the card can edit `boot.scr` and forge the tokens; there is no
signature, and signing is out of scope); anything about the U-Boot
console (physical serial access can change the environment
interactively). FEL boots are refused because `mmc_bootdev` is unset.

The installer boot still always loads
`sun8i-a33-pf1007-installer-ro.dtb` (`pf1007,force-ro` on mmc2). The
read-write DTB is not selected. U-Boot cannot verify the arming record
(it exists only inside the uInitrd cpio) or the pin (any reference
would be another card file). The main user area can open for the rest
of that boot only through the kernel release in
[Trust boundary](#trust-boundary). See
[EMMC-ARMING.md](EMMC-ARMING.md).

### Trust boundary

The kernel keeps a `pf1007,force-ro` host read-only until a store of
`release` on the main-area attribute `/sys/block/<disk>/pf1007_release`.
The store is allowed only when the host has `pf1007,force-ro`, the
attribute is the main user area (hidden on boot0, boot1, and RPMB), the
writer is root with `CAP_SYS_ADMIN`, the buffer is `release` or
`release` plus one newline, and the command line has exactly one
`pf_firstboot=auto`, one `pf_uboot_bootdev=0`, and one
`pf_uboot_script=mmc:0`. The commit is one in-memory atomic on that
card's main `mmc_blk_data`, not a module-global flag. A second store
on that card returns `-EALREADY`. Nothing stores 0 after allocation.
The flag is not on disk. A new probe starts closed. The next boot
starts closed.

Boot0, boot1, RPMB, `MMC_IOC_CMD`, `MMC_IOC_MULTI_CMD`, and
`power_ro_lock` stay blocked on that host after the release.
`force_ro=0` stays blocked outside the main area, and on the main area
until the release.

The installer writes that knob only after `pf_emmc_user_path` (record,
pin, this proof, and node identity) and before the first user-area
write. It does not write the knob on any other path. If the knob
already reads `rw` in this boot, it does not write again.

In production the installer ignores `PF_EMMC_BOOT0`, `PF_BUILDINFO`,
`PF_SD_FW_ENV_CONFIG`, and `PF_INSTALLER_ROOT` from the environment,
and `/init` unsets them before the installer runs. The boot0 mode comes
only from the packed `/etc/pf1007-build` in the initramfs, not from the
boot-partition `BUILDINFO`. A missing packed file means `uboot`, which
requires the runtime proof. The kernel splits its command line on space,
tab, and newline, and a standalone `--` ends the scan.

Standalone, eMMC, and FEL boots lack the three tokens, so the kernel
refuses. The standalone DTB leaves mmc2 disabled. On the installer boot
the only userspace is init's fixed script, its fixed watchdog loops,
and the installer: no network and no login.

Anyone who can edit the SD card can forge the tokens, the record, and
the installer. There is no signature. The tokens are evidence of how
this boot was started, not authentication. A dev-console build
(`PF_DEV_CONSOLE=1`, not a release build) exposes a root shell that
could write the knob.

Today's first-boot kernel uses `sun8i-a33-pf1007-installer-ro.dts`: mmc2
enabled, 4-bit, `pf1007,no-ddr`, `pf1007,force-ro`. `blindAM` still leaves
mmc2 disabled. A read-write DTS, `sun8i-a33-pf1007-emmcE.dts`, is in the
tree (4-bit, no-DDR, non-removable, no `pf1007,force-ro`). The slot script
asks for `sun8i-a33-pf1007-emmc.dtb`. That name is
`sun8i-a33-pf1007-emmc.dts`, which includes emmcE. `installer-rw` includes
emmcE and does not include installer-ro, so mmc2 is enabled without
`pf1007,force-ro` and SD mmc0 stays writable. On a `pf_standalone` boot,
`image/initramfs/init` sources `pf-boot-medium.sh` and exports
`PF_DATA_DISK` when that helper names a disk. The DTBs in this tree are
source. This change does not compile or boot a kernel.

DDR52 hung this eMMC. The link that has been read, read-only, is SDR.
The design stays SDR, no DDR, no HS200. The SPL legacy driver
(`sunxi_mmc_init`, `CONFIG_SPL_DM` off) uses the same mmc2 limit as
U-Boot proper: 4-bit, no HS, 26 MHz. Write stability at SDR is untested.

## 3 eMMC regions and offsets

Sizes of the two Linux partitions come from sysfs at install time. The
offsets below are the layout the file-backed installer writes. A block
device is still refused.

| region | offset / place | content | who may write it |
|---|---|---|---|
| user area head | 0 .. 16 MiB | MBR (disk id `0x50f1007e`), zeros elsewhere in this window except the rows below | Linux, in #64, and only in the order in section 5 |
| user area | 8 KiB | U-Boot emmc variant: eGON SPL, U-Boot proper at 40 KiB | Linux, last, in #64 |
| user area | p1 starts at sector 32768 (16 MiB), type 0x83, 256 MiB | ext4 `PFBOOT`: `slot-a/`, `slot-b/`, each with zImage, `sun8i-a33-pf1007-emmc.dtb`, uInitrd, SHA256SUMS, `COMPLETE`; plus `uInitrd.prev`, `boot.scr`, `VERSION`, `firmware/` | Linux install, then the update path inside `slot-<target>/` only |
| user area | p2 from sector 557056 to the end, type 0x83 | ext4 `PFDATA` (`/data`, with `/config` bind-mounted from `/data/config`) | Linux install (create and seed), then the running system |
| user area env | `0xF0000` and redundant `0xF8000`, each `0x8000` | U-Boot environment, CRC on each copy | U-Boot `saveenv`, and Linux only through `fw_setenv` |
| rest of the 16 MiB head | outside the SPL, U-Boot, and the two env blocks | zeros | Linux, in #64, before the final head write |
| hardware boot0 | offset 0, then zeros | the same SPL plus U-Boot image as the user area at 8 KiB | one-shot U-Boot step only, and only when `PF_EMMC_BOOT0=uboot` |
| hardware boot1 | — | untouched; the stock copy stays | nobody |
| RPMB | — | untouched | nobody |
| EXT_CSD | `PARTITION_CONFIG` stays as found | untouched; no `mmc extcsd write` | nobody |

p1 also holds `firmware/` copied from the SD card's `p1/firmware/`, with
the hash checked. The update path does not write `firmware/`. The stock
Android partitions are not kept on the eMMC. The stock bootloader and
Android remain only in `PFBACKUP` on the SD card.

In the running system, eMMC p1 is not left mounted. The update path mounts
it only for apply, `rw,nosuid,nodev,noexec` at `/run/pf-p1`, then unmounts.
#64 keeps that policy. See [UPDATES.md](UPDATES.md).

`image/update/fw_env.config` already names `/dev/mmcblk2` at `0xF0000` and
`0xF8000`, each `0x8000`. That file is the Linux view of the env. It is not
a write.

## 4 U-Boot configuration contract

`image/uboot/emmc.config` is the fragment for that variant. `make image-uboot`
merges it onto `pf1007l_backup_defconfig` and
`image/uboot/check-emmc-config.sh` checks the produced `.config` before
compile. The required configuration:

| setting | value |
|---|---|
| `BOOTDELAY` | `-2` (no wait, no prompt for a UART command) |
| fastboot, UMS | off |
| `SUPPORT_EMMC_BOOT` | off |
| `CONFIG_BOOTCOUNT_LIMIT` | off. `boot-emmc.cmd` counts. Turning the U-Boot counter on as well counts one boot twice and rolls back early |
| `CONFIG_ENV_IS_IN_MMC` | `y` |
| `CONFIG_ENV_REDUNDANT` | `y` (two copies, each with its own CRC) |
| `CONFIG_ENV_OFFSET` | `0xF0000` |
| `CONFIG_ENV_OFFSET_REDUND` | `0xF8000` |
| `CONFIG_ENV_SIZE` | `0x8000`. The sunxi default `0x10000` must not be left in place: a 64 KiB block at `0xF0000` overlaps the copy at `0xF8000` |
| `CONFIG_ENV_MMC_EMMC_HW_PARTITION` | unset or 0 (user area, not a hardware boot partition) |
| `CONFIG_ENV_MMC_USE_DT` | off, so the offsets above are the ones used |
| `CONFIG_ENV_MMC_DEVICE_INDEX` | `1`. eMMC is U-Boot mmc 1 and Linux `mmcblk2`. Matches `image/update/fw_env.config`. On MMC boot, `mmc_get_env_dev()` already returns 1 for `BOOT_DEVICE_MMC2`; this index is the FEL/RAM fallback |
| `CONFIG_BOOTCOMMAND` | the single line in `image/uboot/emmc-bootcmd.txt`, with `CONFIG_USE_BOOTCOMMAND=y`. It sets `devtype=mmc`, `devnum=1`, `distro_bootpart=1`, then loads and sources only `mmc 1:1` `/boot.scr`. `CONFIG_DISTRO_DEFAULTS` is off. `boot_targets` still exists in `include/configs/sunxi-common.h` (`BOOTENV`) and is not this command. With `CMD_PXE` and `CMD_DHCP` off the leftover string is `fel mmc_auto ` (trailing space). `check-emmc-env.sh` asserts that exact value and forbids `pxe`/`dhcp`/`tftp`/`usb`/`sd` |
| `CONFIG_ENV_WRITEABLE_LIST` | `y`. `ENV_APPEND` is selected. The static list is `image/uboot/emmc-env-flags.h` (`boot_slot:sw`, `bootcount:sw`, `upgrade_available:sw`, `rollback:sw`), applied with eMMC-only `KCFLAGS -include`. `bootcmd`, `preboot`, `bootlimit`, `altbootcmd`, and `pf_try` are not in the list |
| `CMD_NET`, `CMD_PXE`, `CMD_BOOTP`, `CMD_TFTPBOOT`, `CMD_DHCP`, `CMD_NFS` | off. `boot-emmc.cmd` does not use them |

`boot-emmc.cmd` reads and writes these environment names. The script's own
assignments win over a value left by Linux or by an SD card:

| name | what the script does | trusted from Linux or from the SD card? |
|---|---|---|
| `boot_slot` | keeps `a` or `b`; any other value becomes `a` in RAM | Linux may store `a` or `b` only through `fw_setenv` in the update apply path. Any other value is ignored. An SD `boot.scr` is not the source |
| `bootcount` | empty becomes 0; while `upgrade_available=1` the script adds 1 and `saveenv` | Linux may store 0 through `fw_setenv` when it starts a trial or commits. The script's add is the counter |
| `bootlimit` | set to 3 in RAM on every boot, before the compare | no. A stored value is overwritten |
| `upgrade_available` | only `1` is kept; anything else becomes 0 in RAM, and that correction is not saved by itself | Linux may store `1` (apply) or `0` (health commit) through `fw_setenv`. Any other value is ignored |
| `altbootcmd` | the script defines it every boot. The command flips `boot_slot`, sets `upgrade_available=0`, `bootcount=0`, `rollback=1`, clears itself, and `saveenv`. After `run`, the script defines it again in RAM | no. It is not left as a saved command for the next boot, and it is not taken from Linux or from the SD card |
| `rollback` | when it is `1`, the command line gains `pf_rollback=1` | set by the script's own `altbootcmd`. The health-commit path clears it through `fw_setenv`. A value from the SD card is not a source |
| `pf_try` | set by the script to the current `upgrade_available`, or to the literal `fallback` when the chosen slot has no `COMPLETE`. It is not an environment input | no. Linux and the SD card do not supply it |

The built-in default `bootcmd` is the fixed eMMC command in
`image/uboot/emmc-bootcmd.txt`. `image/uboot/check-emmc-env.sh` checks
that line in the compiled default environment (`u-boot-initial-env`)
after the eMMC compile, and it rejects a built-in `preboot`.

A valid stored MMC environment is imported with `H_EXTERNAL` after the
built-in default is loaded (`env/env.c`, `env/mmc.c`). With
`CONFIG_ENV_WRITEABLE_LIST`, `env_flags_validate` rejects that import
unless the name has `ENV_FLAGS_VARACCESS_WRITEABLE` (`env/flags.c`).
Unlisted names, including `bootcmd` and `preboot`, stay at the built-in
default. This is proven by reading that source. It is not proven on a
frame. Kconfig help for `ENV_WRITEABLE_LIST` is stronger than the
implementation: CLI `setenv` is `H_INTERACTIVE` (`cmd/nvedit.c`) and
`env_set` is `H_PROGRAMMATIC` (`env/common.c`), so `boot-emmc.cmd` can
still `setenv` names that are not in the static list. Host `fw_setenv`
writes the env blob and does not apply the `H_EXTERNAL` check; the next
U-Boot load is what rejects an unlisted stored `bootcmd`.

### SD FAT environment

The SD build merges `image/uboot/sd.config` only. That fragment sets
`CONFIG_ENV_WRITEABLE_LIST=y` and `CONFIG_ENV_APPEND=y`. `ENV_APPEND` is
also selected by `ENV_WRITEABLE_LIST`. `image/ubuild-inner.sh` asserts
both after `olddefconfig`. The SD compile passes
`KCFLAGS -include image/uboot/sd-env-flags.h`. The eMMC compile still
uses `image/uboot/emmc-env-flags.h` and does not use the SD header.

`CFG_ENV_FLAGS_LIST_STATIC` for the SD build is `pf_emmc_boot0:sw`
(string, writeable). That is the only listed name.

`pf_emmc_boot0` is listed because `image/boot/boot.cmd` reads
`${pf_emmc_boot0}` and, after the one-shot succeeds, runs
`setenv pf_emmc_boot0` and `saveenv`. The Linux writer stores
that name in `uboot.env` with value 1. The FAT import is `H_EXTERNAL`
(`env/fat.c`). Without the writeable flag the request would be rejected
and the one-shot would never see it.

These names are not listed:

- `bootcmd`, `preboot`, `bootargs`, `boot_targets`. They are boot policy.
  The compiled-in default is `bootcmd=run distro_bootcmd`. `boot.cmd`
  sets `bootargs` in RAM on every boot. A stored value must not replace
  them. `ENV_APPEND` keeps the compiled-in default when the import
  rejects an unlisted name.
- `bootlimit`, `altbootcmd`, `pf_try`. They belong to the eMMC trial
  boot. `boot.cmd` does not read or save them.
- `pf_emmc_boot0_pad`, `pf_emmc_boot0_expect`, `pf_emmc_boot0_bytes`,
  `pf_emmc_boot0_over`, `pf_emmc_boot0_blocks`. `boot.cmd` computes them
  with `setexpr` in RAM. The block count rounds up. They are not a
  stored contract. `pf_emmc_boot0_mod` is not set.
- `pf_emmc_boot0_request`. It is a shell function in
  `image/installer/lib/emmc-write.sh`, not a U-Boot environment name.
- `boot_slot`, `bootcount`, `upgrade_available`, `rollback`. The eMMC
  update path stores those in the eMMC environment. They are on the
  eMMC flags list, not this one.

CLI `setenv` is still `H_INTERACTIVE`, so `boot.cmd` can `setenv` names
that are not in the list. The Kconfig help is stronger than that. The
FAT load is what rejects an unlisted stored name.
`tests/uboot/test_sd_env_override_sandbox.sh` compiles that rejection
and is part of `make test`. It is not a frame result.

`uboot.env` is still packed from the SD `u-boot-initial-env` text so
the file is measurable and first boot is not an empty environment. That
file is not the source of `bootcmd`.

A present `uboot.env` whose CRC does not match is left unchanged.
`store` of set or clear fails. A missing file may still be created on
a successful set. `check` fails closed on a bad CRC.

A fourth boot with `upgrade_available=1` is the one that runs
`altbootcmd` (counts 1, 2, 3, then the compare `bootcount > bootlimit`).
Details of apply and of the health commit are in [UPDATES.md](UPDATES.md).
The commit runs only on a boot whose command line has `pf_slot=`, and only
for `pf_try=1` or `pf_rollback=1`. It waits until the UI healthy file, the
touch device, `wlan0`, and `wpa_supplicant` are all present, and it gives
up after 20 minutes without writing the environment. The UI healthy file
itself is 120 seconds of UI uptime. That frame path is untested until #64
has installed the eMMC.

## 4b What U-Boot may write

U-Boot may write:

- The environment, only via `saveenv`, and only the two user-area copies
  in section 3. `boot-emmc.cmd` does this when it counts a trial boot and
  when `altbootcmd` runs.
- Hardware boot0, once, in the SD U-Boot one-shot, and only when
  `PF_EMMC_BOOT0=uboot`. That step is a `boot.scr` mode on the SD card. It
  loads `p1/install/boot0.bin`, writes hardware boot0, reads it back, and
  returns to Linux. Linux then checks with a read-only read. `boot0.bin`
  is the same image as the user area at 8 KiB. `skip` does not write.
  There is no Linux boot0 write. Linux would request the one-shot by
  setting the variable pf_emmc_boot0 to the value 1 in the SD card's
  FAT env file (`uboot.env` on PFREPORT, MBR p4, `env_t` CRC32 +
  `ENV_SIZE-4`, sunxi `ENV_SIZE` 0x10000, not redundant). That store
  stays unreachable until `pf_emmc_arming_allowed` is true. The file
  name and location come from `image/uboot/sd.config` (`ENV_IS_IN_FAT`,
  `ENV_FAT_FILE=uboot.env`, `ENV_FAT_INTERFACE=mmc`,
  `ENV_FAT_DEVICE_AND_PART=:4`, which SD boot resolves to mmc 0:4).
  The owner observed that file through a stand-in copy of the frame's
  p4 file (`docs/SD-ENV-MEASURE.md`). The record
  `image/installer/lib/sd-env.verified` is committed, so arming is true
  when the boot0 pin matches. A U-Boot UART log of the FAT load during
  boot was not available.
  `pf_emmc_arming_allowed` also requires the boot0 pin to match.
  Production `pf_emmc_user_path` calls that predicate. See
  [EMMC-ARMING.md](EMMC-ARMING.md).
  FAT import of that file uses `H_EXTERNAL`. Only `pf_emmc_boot0` is
  writeable (`image/uboot/sd-env-flags.h`). A bad CRC is not rewritten
  by the Linux store. See the SD FAT environment section above.

U-Boot must not write:

- hardware boot1, RPMB, or EXT_CSD
- eFuses or SID
- the user area outside `saveenv` (the install writes to the user area are
  Linux, in #64, not U-Boot)
- the SD card, except `saveenv` of `uboot.env` on the FAT report partition
  (p4, PFREPORT). The one-shot only reads the script and `boot0.bin` from
  the card.

Linux must not write hardware boot0, boot1, RPMB, EXT_CSD, or eFuses.
`tests/update/test_static_no_blockwrite.sh` already rejects block writes
under the update sources. The installer tripwire rejects an installer
write to the eMMC device nodes. #64 adds `tests/emmc/test_no_never_list.sh`
for the same rule on the install sources.

## 5 Linux-side contract

Two layers. The file-backed path runs both. Production may bind the
identified user-area block node when `pf_emmc_arming_allowed` is true,
the BROM SD-first proof holds or the mode is skip, and the node identity
checks pass. The record is committed and arming is true when the pin
matches. The proof is the runtime SD-boot check in section 2. A marker
file is not proof. The installer boot still loads the read-only DTB.
The kernel can open the main user area for the rest of that boot only
through the [trust boundary](#trust-boundary). The test path
(`PF_INSTALLER_TEST=1`) still refuses a block device and writes only a
regular file.

### Installed now: install preflight, no write

Choosing Install on the `install` target runs `target_preflight` before
`target_apply`. `none` still skips consent, and its preflight returns
success. The frame installer binary has no environment or argv override
for the decision. The shell passes `--decision` only when
`PF_INSTALLER_TEST=1`.

Preflight returns failure unless all of the following hold. A failure logs
a reason with no secrets and no path beyond a basename, shows E-21 or E-22,
does not call `target_apply`, and does not return success. E-21 means the
backup failed its check. E-22 means the backup is missing or incomplete.
E-20 is the screen when the check passed and this build cannot install yet.
The #64 write-failure codes stay in the table below.

1. `MANIFEST.txt` has one `raw_sha256` line and one `raw_bytes` line, each
   a single field. A missing file, a missing line, a duplicate, or an
   extra `=` refuses.
2. `raw_sha256` passes `pf_manifest_sha_ok` (64 lowercase hex) and
   `raw_bytes` passes `pf_manifest_bytes_ok` (no leading zero, at most
   9223372036854775807). `raw_sha256` must not equal the hash on line 1
   (that line is the gzip).
3. `pf_install_full_verify` then runs. It does not look at markers, at
   `gz_hashed_mtime`, at `stat` mtime, or at `PF_FORCE_REHASH`. It always
   hashes. It refuses unless:
   - line 1 names `emmc-user.img.gz`, and the file's size and SHA-256
     equal that line;
   - a full decompress
     (`pf_streamstat` of the gzip, then `gzip -dc`, then `pf_streamstat`
     to `/dev/null`) yields SHA-256 equal to `raw_sha256` and a byte count
     equal to `raw_bytes`;
   - both stat files exist and parse, and `gzip`'s own status is 0. There
     is no `pipefail`; the gzip status is saved inside the subshell.

The size-and-mtime shortcut stays only in `pf_marker_verify_backup`, for
later boots, and only while nothing writes the eMMC. That is a different
function. Preflight does not call it.

### File-backed write, after that gate

The write path runs a full `target_preflight` before any write. That is
the same function the consent path uses, so the raw-pair rule and
`pf_install_full_verify` both apply. It also runs the list below. A
failure of `target_preflight`, or of the `boot0.bin.gz` check, the
`raw_bytes` bound, the identity check, the layout check, or the
wall-clock cap, is E-20 on the write path and must not write. A
consent-time failure stays E-21 or E-22 and writes nothing. The write
path does not call `pf_marker_verify_backup`. A result from the
background backup check is not a write precondition. The target is a
regular file that passed the gate. A block device is refused before
this function runs.

The full `target_preflight`, plus that list, runs once at the start of
each boot, including a resume. It is not repeated before zero in that
same boot.
Markers, including `backup.done`, never replace this check. The
size-and-mtime shortcut in `pf_marker_verify_backup` is not used here.
Markers record progress only.

- `boot0.bin.gz` exists. Its size and SHA-256 match its manifest line.
  When `boot0_raw_sha256` and `boot0_raw_bytes` are both present, the
  decompressed hash and byte count match them. When both are absent,
  `gzip -t` passes and the decompressed size is a positive multiple of
  512 and equals the live boot0 node when that size is known. One of the
  two keys alone fails. Otherwise the result is E-20 and there is no write.
  `boot1.bin.gz` stays in the backup and is not a write precondition.
  `ext_csd.bin` is.
- Live user-area bytes equal `emmc_bytes` when that key is present, and
  otherwise equal `raw_bytes`. The value is greater than zero. The verify
  has a wall-clock cap.
- The eMMC identity matches the manifest: that size, `emmc_name` only when
  the key is present, and the ext_csd hash (`ext_csd_sha256` when present,
  otherwise the `ext_csd.bin` line). The backup `ext_csd.bin` hashes to it.
  Until a user-area step has started, a byte-for-byte live ext_csd match
  is the fresh-stock path. A passing compare in that boot writes
  `p1/firstboot/install.identity` before step 3 starts: the live ext_csd
  hash, plus sysfs `device/cid` and `device/serial` of the eMMC node.
  A live hash that does not match is a reinstall of the same card only
  when all of the following hold. `install.identity` is a regular file,
  not a symlink, and its `ext_csd_sha256` equals this backup's hash. Its
  cid and serial match the live device. That compare ignores case. The
  serial is the kernel sysfs form, an optional `0x` prefix and hex digits.
  Both ext_csd texts are exactly 512 bytes of hex. SEC_COUNT (bytes
  212-215) matches and is not zero. Every byte not on the allowlist
  matches. The reinstall path does not set the live-ok flag and does not
  rewrite `install.identity`, so the recorded hash stays the backup hash.
  Bytes that may differ: 15 CMDQ_MODE_EN, 26 FFU_STATUS, 31 BARRIER_CTRL,
  33 CACHE_CTRL, 34 POWER_OFF_NOTIFICATION, 35 PACKED_FAILURE_INDEX,
  36 PACKED_COMMAND_STATUS, 54-55 EXCEPTION_EVENTS_STATUS,
  56-57 EXCEPTION_EVENTS_CTRL, 58 DYNCAP_NEEDED, 59 CLASS_6_CTRL,
  110 and 111, vendor-specific bytes (JESD84-B51 VENDOR_SPECIFIC_FIELD
  64-127) observed to change after install on this chip,
  161 HPI_MGMT, 174 BOOT_WP_STATUS, 175 ERASE_GROUP_DEF,
  179 PARTITION_CONFIG, 183 BUS_WIDTH, 185 HS_TIMING, 187 POWER_CLASS,
  191 CMD_SET, 242-245 CORRECTLY_PRG_SECTORS_NUM, 246 BKOPS_STATUS,
  267 PRE_EOL_INFO, 268-269 DEVICE_LIFE_TIME_EST_TYP_A and TYP_B,
  270-301 VENDOR_PROPRIETARY_HEALTH_REPORT, 505 EXT_SECURITY_ERR.
  Cid, serial, SEC_COUNT, and every other byte must match, including
  reserved bytes, vendor-specific bytes 64-127 other than 110 and 111,
  and firmware version.
  Missing, short, or unparseable identity data refuses.
  A refusal logs `identity mismatch check=` and one of `cid`, `serial`,
  `capacity`, `ext_csd`, or `identity-file`. Capacity and ext_csd refusals
  also log the differing byte offsets in decimal, and the field name when
  that byte has one. The log does not include cid, serial, hash, or
  register values.
  After a user-area step has started, the live ext_csd is not compared
  again. The marker must exist, its ext_csd hash must equal the backup's
  expected hash, and its cid and serial must equal the live device.
  The serial compare ignores case. Otherwise the result is E-20.07.
  A step marker alone is not enough. `install.identity` alone is not enough.
- The eMMC is still the stock layout or our own partial-install layout.
- Before any hardware boot0 write, this unit has the read-only proof in
  section 2: its BROM boots an SD card that contains our SPL before the
  eMMC. Otherwise there is no boot0 write.
- Battery check does not apply (mains frame). A free-space check is not
  required.

Write order. Each step is idempotent and resumable. Markers live in
`p1/firstboot/install.*` with a sha256. The screen shows one progress
line. At most one automatic retry of a write per boot. A second failure
stops. Markers record progress only.

1. Full `target_preflight` in this boot, plus the list above. No write.
   This is not `backup.done`, and it does not use `pf_marker_verify_backup`.
2. Stage `p1/install/head16m.img`, `boot0.bin`, `boot0.sha256`, and
   SHA256SUMS from the release files. The ext4 images stay in the work
   directory. Step 2 does not change the eMMC.
3. Do not repeat the full preflight before zeroing in this boot. Zero
   0..16 MiB first, so a half-installed eMMC has no stock eGON at
   8 KiB. Then zero from 16 MiB to the end. Try `blkdiscard -z`, then
   `dd`. On resume, the full `target_preflight` runs again in that boot,
   immediately before the next write.
4. Write p1 (the ext4 image). `mke2fs -t ext4 -L PFDATA` on p2. Seed
   `/data` empty.
5. Write the first 16 MiB last (MBR, U-Boot at 8 KiB, environment). A
   power loss before or during this step leaves no bootable eMMC. The
   BROM boots the SD card again and the installer resumes.
6. Read back every written region and compare SHA-256. A mismatch stops
   with E-22. No further write.
7. Boot0 step from `PF_EMMC_BOOT0`. Default `uboot` is option A: Linux
   never writes boot0/boot1/RPMB/EXT_CSD. It re-verifies staged
   `install/boot0.bin` against both pins. Before any one-shot request,
   marker, or reboot, `pf_emmc_sd_env_verified` must be true. The
   record is committed. The step fails closed with E-23
   `sd env unverified` when that record does not verify. There is no
   production writer for the one-shot flag. `pf_emmc_arming_allowed` is
   true only when that record verifies and the boot0 pin matches. On
   this tree both match, so arming is true. Production
   `pf_emmc_user_path` calls that predicate and also requires the BROM
   SD-first proof (or skip mode) and the identified user-area node.
   That proof is the runtime check in section 2. A marker file is not
   proof. The installer boot still loads the read-only DTB. The kernel
   can open the main user area for the rest of that boot only through
   the [trust boundary](#trust-boundary).
   On the next boot (E-24 resume) the step checks that
   `pf_emmc_boot0` is cleared and does a read-only readback of the
   hardware boot0 node against the pin. Resume does not request again.
   Without the section 2 proof there is no request. `skip`
   writes nothing to boot0 and is only for development and tests.
   There is no `linux` value. Step 7 is only reachable after steps 1-6.
   With the record committed, steps 1-6 write the user area only after
   the section 2 proof (unless the mode is skip) and the kernel release
   in the [trust boundary](#trust-boundary). A boot that fails the proof
   is refused unless the mode is skip. Frame test of
   option A is still open. The U-Boot-side load of the SD FAT env file during boot is
   still not independently captured. See [EMMC-ARMING.md](EMMC-ARMING.md).
8. `install.done`, then the "remove the card" screen. The card keeps the
   backup and `decision=install`. Booted again with `install.done`, it is
   the recovery card: reinstall only after the same 3 second hold, or
   remove the card to start from the eMMC. No automatic action.

Error screen for E-20 before any user-area write: eMMC unchanged; the
frame still starts from this card; the backup on the card is safe; leave
the card in and report. After a write has started, E-20..E-24 use: the
internal storage was partly changed; the frame still starts from this
card; the backup on the card is safe; leave the card in and report.
The unchanged sentence is used only when every writer try that ran
failed before `write()`, or failed at `write` with errno 1, 13, or 30
(`EPERM`, `EACCES`, or `EROFS`) and accepted zero bytes, and none
succeeded. Before `write()` means the writer stopped at `args`, `path`,
`open`, `fstat`, `devino`, `rdev`, `statfs`, `size`, `range`, `seek`,
`input`, or `memory`. A write with any other errno, a read, an fsync,
a close, an unknown stage, a line that does not parse, a try with no
byte count, or any accepted write, stays on the partly-changed
sentence. A user-area step marker that was already on the card when
this boot began that step also stays on the partly-changed sentence:
the byte count is only this process, and an earlier boot may have
written. Same
report and sanitizer as the installer. The report `why=` field names the
preflight sub-check. Codes:

| code | when |
|---|---|
| E-20 | preflight failure, including a missing or bad `boot0.bin.gz`, the eMMC is not the stock layout or our partial-install layout, or the one-way kernel release was refused; no user-area write |
| E-21 | a write failed |
| E-22 | read-back mismatch; stop; no later step |
| E-23 | boot0 step failed |
| E-24 | power loss seen on resume; resume, do not start over blindly |

## 6 Failure and recovery matrix

Rows marked "design" are the file-backed host path. They are not a frame
block write. Rows marked "now" are the current update and installer
behaviour.

| event | result |
|---|---|
| Install preflight fails (bad raw pair, or full gzip check fails) (now) | log the reason, error screen E-21 or E-22, no `target_apply`, no eMMC write |
| Power loss before #64 step 5 (design) | no new eGON at eMMC 8 KiB; next boot is the SD card; installer resumes from the markers only after a full `target_preflight` in that boot |
| Power loss during step 5 (design) | eMMC is not bootable; SD card still boots; installer resumes from the markers only after a full `target_preflight` in that boot |
| Read-back mismatch (design) | E-22, stop, no later write, one retry at most on a later boot |
| Boot0 step fails (design) | E-23; Linux does not write boot0 to "finish" it |
| Card left inserted after a successful install (design) | BROM boots the card; recovery screen; no automatic reinstall |
| Card removed (design) | BROM boots the eMMC |
| Trial slot does not become healthy within 20 minutes (now, host-tested; frame-untested) | no commit; the script reboots only while `bootcount` is below 3 and `upgrade_available` is 1; the fourth boot runs `altbootcmd` |
| `altbootcmd` (now, in `boot-emmc.cmd`) | other slot, `upgrade_available=0`, `bootcount=0`, `rollback=1`, saveenv |
| Both slots lack `COMPLETE` (now, in the script) | nothing to load; repair is the recovery card |
| Cut during an env `saveenv` (design of the redundant CRC) | one of the two copies still has a valid CRC; the other may be the old or the new block |
| SD card with our SPL inserted at any time (verified on one unit) | BROM boots the SD card, not the eMMC |

The recovery card is the repair for a bad install and for a bad update.
Signing does not stop a person with the card from booting their own SPL.
That is the accepted physical limit.

## 7 What is verified vs untested today

Verified on a host, in this tree:

- Install preflight refuses a bad raw pair and a gzip whose bytes, size,
  or decompressed image do not match the manifest, including when the
  later-boot check would skip hashing.
- The frame build of the installer does not contain the decision
  environment names, and `--decision` is a usage error there.
- `boot-emmc.cmd` slot choice, the count 1, 2, 3, then rollback, and the
  `COMPLETE` fallback. This is a host shell test, not a frame boot.
- The update apply and commit tools, against files, including "no block
  write" under the update sources.
- The installer does not open the eMMC device nodes for write
  (`tests/installer/test_emmc_write_tripwire.sh`).

Checked on one unit, read-only, before this tree's install work:

- BROM boots an SD card at 8 KiB before the eMMC. One unit only.
- eMMC reads at SDR. DDR52 hung this eMMC.
- FEL and UMS read. UMS write was not tried.

Not tested on a frame, and not run by this tree:

- Any Linux write to a real eMMC block device. The host tests write a
  regular file only.
- Any U-Boot write to the eMMC, including `saveenv` on the real env blocks
  and the one-shot boot0 write. The SD script contains the one-shot. It
  was not executed on a frame. The host boot0 step is a test double.
- Whether this unit's BROM actually boots hardware boot0 ahead of the user
  area at 8 KiB. Option A (write both copies) is an inference from a public
  boot-ROM image, not a measurement on this unit. `PARTITION_CONFIG` on
  the unit that was read was the boot-ack / boot-from-boot0 setting. This
  document does not repeat the probe sequence.
- The eMMC U-Boot has no SD or network fallback, by design. Recovery is
  the SD card winning in the BROM. A frame boot of that path is still
  untested.
- A forced bootcount fallback on a frame.
- Write stability at SDR.
- The 20 minute health commit on a frame.

## 8 Acceptance checklist for #64

- [ ] `make test` passes, including every `tests/emmc/` script below.
- [ ] `PF_EMMC_BOOT0` defaults to `uboot`. `skip` writes nothing. There is
      no `linux` value and no Linux boot0 write.
- [ ] After install, the hardware boot0 hash and the user-area image at
      8 KiB both match the built image.
- [ ] `tests/emmc/test_install_layout.sh`: MBR id and partitions, U-Boot at
      8 KiB, both env copies have valid CRCs, zeros through 16 MiB, p1
      contents and `firmware/` match the SD card, p2 label, boot0 matches
      for `uboot` and is unchanged for `skip`, boot1 unchanged.
- [ ] `tests/emmc/test_install_resume.sh`: kill at each of steps 2..8 and
      re-run; the result matches a clean run. A kill before step 5 leaves
      no eGON at 8 KiB on the fake eMMC.
- [ ] `tests/emmc/test_install_errors.sh`: E-20 writes nothing; E-21; E-22
      stops and does not run a later step; E-23; the report is sanitized.
- [ ] `tests/emmc/test_standalone_medium.sh`: p2 of mmc2 when
      `pf_boot=mmc2`, otherwise p2 of mmc0.
- [ ] `tests/emmc/test_no_never_list.sh`: no write to `mmcblk*boot1`, RPMB,
      `force_ro`, `mmc extcsd write`, or eFuse/SID. #64 also runs a dynamic
      check on the install path, not only a static search of the shell
      sources.
- [ ] `tests/emmc/test_dts.sh`: installer-rw and emmc DTBs have mmc2 okay,
      no-DDR, and no DDR or HS200 flags. blindAM still has mmc2 disabled.
- [ ] `boot0.bin.gz` exists. Its size and SHA-256 match its manifest line.
      A full decompress succeeds, with the hash and byte count matching
      the manifest. Otherwise the result is E-20 and there is no write.
- [ ] The write path runs a full `target_preflight`, the same function the
      consent path uses, so the raw-pair rule and `pf_install_full_verify`
      both apply, plus the #64 checks in section 5. It runs in the same
      boot, immediately before zeroing the user area in step 3, and again
      on every resume, immediately before the next write. Markers,
      including `backup.done`, never replace this check. The size-and-mtime
      shortcut in `pf_marker_verify_backup` is not used. A result from the
      background backup check is not a write precondition.
- [ ] Before any hardware boot0 write, this unit has the section 2
      read-only proof: its BROM boots an SD card that contains our SPL
      before the eMMC. The installer derives that proof at runtime from
      this boot's command line, the SD sysfs host, and the p1 mount. A
      marker file on the card is not the proof. Otherwise there is no
      boot0 write.
- [x] Build-time check of the produced U-Boot `.config`: `CONFIG_ENV_SIZE`
      is `0x8000`, `CONFIG_ENV_OFFSET` is `0xF0000`,
      `CONFIG_ENV_OFFSET_REDUND` is `0xF8000`, `CONFIG_BOOTCOUNT_LIMIT` is
      off, and `CONFIG_ENV_MMC_DEVICE_INDEX` is `1` (Linux `mmcblk2`).
      `image/uboot/check-emmc-config.sh` runs before the eMMC compile.
- [ ] Boot test: `fw_printenv` and U-Boot read each other's environment.
- [x] Source reading: a stored MMC `bootcmd` is rejected on import
      (`CONFIG_ENV_WRITEABLE_LIST`, `H_EXTERNAL` in `env/flags.c`). The
      built-in default stays the line in `image/uboot/emmc-bootcmd.txt`.
      `tests/uboot/test_emmc_env_override_sandbox.sh` compiles that
      rejection and is part of `make test`. It is not a frame result.
      A frame test of a hostile stored env is still open.
- [x] Source reading: a stored SD `bootcmd` and `preboot` are rejected
      on FAT import (`CONFIG_ENV_WRITEABLE_LIST`, `H_EXTERNAL` in
      `env/fat.c` and `env/flags.c`). The static list is
      `pf_emmc_boot0:sw` in `image/uboot/sd-env-flags.h`.
      `tests/uboot/test_sd_env_override_sandbox.sh` compiles that
      rejection and is part of `make test`. It is not a frame result.
- [ ] In the running system, eMMC p1 is not left mounted. The update path
      mounts it only for apply, `rw,nosuid,nodev,noexec` at `/run/pf-p1`,
      then unmounts. #64 keeps that policy.
- [ ] Frame test, owner's explicit yes: full install, card removed, boot
      from the eMMC, UI and Wi-Fi, `/data` on eMMC p2, health commit, card
      reinserted shows the recovery screen, power loss during the zero
      step resumes. Record timings and any mmc errors.
- [ ] Frame test, owner's explicit yes: forced bootcount fallback to the
      previous slot.
- [ ] The pull request lists each untested item and its result, including
      U-Boot writes, Linux writes, a stored `bootcmd` overriding the
      built-in eMMC command, and whether this unit boots from hardware
      boot0.

Tests use a regular file as the fake eMMC and the fake SD card. They never
open a real block device. `make test` must not be able to reach a write.

## 9 Open questions

- Does this unit's BROM boot hardware boot0 before the user area at 8 KiB?
  Option A assumes yes, from a public ROM image, not from this unit.
- `CONFIG_ENV_MMC_DEVICE_INDEX` is 1 (eMMC = U-Boot mmc 1 = Linux
  `mmcblk2`).
- Does #64 rename `sun8i-a33-pf1007-emmcE.dts`? This tree ships a second
  DTS, `sun8i-a33-pf1007-emmc.dts`, and keeps the emmcE name. installer-rw
  is in the tree and includes emmcE.
- The eMMC U-Boot does not try an SD `boot.scr`, USB, PXE, DHCP, TFTP,
  or FEL. That fallback is not added. Recovery is an SD card that wins
  in the BROM, which already boots the card before the eMMC.
- The runtime SD-boot proof is implemented (section 2). Still open:
  the one-unit BROM order after boot0 or user-area contents change,
  whether the card is still inserted on the next boot, and any
  signature over `boot.scr` (out of scope). A marker file is not proof.
  Choosing the read-write DTB is not implemented. The kernel one-way
  release is the trust boundary in section 2. See
  [EMMC-ARMING.md](EMMC-ARMING.md).
- Frame measurement of the SD FAT env file name and location is
  answered for the stand-in copy. On 2026-12-01, between 9:54 and
  9:56 PM America/Phoenix (MST), the installer SD card booted the #103
  image (build `PF_BUILD_SHA`
  `64547447e945b8293e88ee608584e0201e1c50b0`, tree identical to main
  `0687c84ebacefbf475b7cc52387e6667e1a2de4c`,
  `SOURCE_DATE_EPOCH=1796118592`, `PF_EMMC_TARGET=install`,
  `PF_EMMC_BOOT0=uboot`). The SD FAT report partition (p4, PFREPORT)
  was mounted at `/report` (vfat) and held `uboot.env` of 65536 bytes,
  sha256
  `357b4f73751f1664a8b61ebefebb8b1cd0bc226859ac134de8eb7d428bdb23e8`
  (the packed p4 env from that image build). The file was copied off
  the frame into a stand-in directory. On the host,
  `tools/frame/measure-sd-env.sh` exited 0 and printed
  `RESULT sd-env-location=<standin>/uboot.env size=65536 crc=ok name=uboot.env`.
  eMMC sysfs ro flags were 1 (user area, boot0, boot1). Nothing was
  written to the frame. The owner committed
  `image/installer/lib/sd-env.verified` from that report.
  `tools/emmc-arming-status.sh` prints `ARMING_DANGEROUS=1` on a packed
  initramfs from this tree. Evidence stays in the owner's sd-env-measure/boot2 log
  directory, `RESULT.txt`, and the measurement notes. The U-Boot-side
  load of that file during boot is still open: a U-Boot UART log of
  the FAT load was not available. See [EMMC-ARMING.md](EMMC-ARMING.md)
  and [SD-ENV-MEASURE.md](SD-ENV-MEASURE.md).
- Frame test of option A (one-shot `pf_emmc_boot0`, readback) and of
  a hostile stored env on a unit. The SD import guard is checked by
  `tests/uboot/test_sd_env_override_sandbox.sh`. That check is not a
  frame result.
- The eMMC SPL size limit is `0x5e00` (same SRAM limit as the SD build).
  The eGON length must be at or below `0x8000` so SPL ends before U-Boot
  proper at 40 KiB.
- Is one automatic write retry per boot the right cap once a frame has
  shown real SDR write errors? The design starts at one.
- The signed raw-FIT re-layout stays a later reinstall. This contract does
  not start that layout early.
