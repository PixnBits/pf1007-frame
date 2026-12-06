# eMMC production arming

`image/installer/lib/sd-env.verified` is committed. It is a regular
file, mode 644, with the four lines in
[Record: what was measured](#record-what-was-measured).
`tools/emmc-arming-status.sh` on a packed initramfs from this tree prints
`sd_env_record=ok`, `boot0_pin=ok`, `brom_proof_producer=runtime`, and
`ARMING_DANGEROUS=1`.

Arming is that record and the boot0 pin. A production user-area write
also requires the runtime SD-boot proof (or boot0 mode `skip`). The
proof is derived from this boot's command line, the SD sysfs host, and
the p1 mount. A `p1/firstboot/brom-sd-first` file is not proof. The
installer boot still loads the read-only DTB. The kernel can open the
main user area for the rest of that boot only through the one-way
release in [Trust boundary](#trust-boundary). See
[EMMC-UBOOT-CONTRACT.md](EMMC-UBOOT-CONTRACT.md).

## What arms

`pf_emmc_arming_allowed` is true only when both hold:

1. The SD env verification record is present and valid: four lines,
   `name` and decimal `size` matching `image/installer/lib/sd-fw_env.config`,
   `crc=ok`, `measured_by=owner`. See [SD-ENV-MEASURE.md](SD-ENV-MEASURE.md).
2. The boot0 pin file matches `PF_EMMC_ARM_BOOT0_SHA256`
   (`image/uboot/boot0.sha256`, also listed in
   [BOOT0-PIN.md](../image/uboot/BOOT0-PIN.md)). On the device that file is
   `/usr/lib/pf1007/boot0.sha256`.

A production user-area write also needs the runtime SD-boot proof or
boot0 mode `skip`. Production derives that proof from this boot. It
does not read a `brom-sd-first` file. Test mode still accepts
`PF_BROM_SD_FIRST=1` and that marker.

`PF_BROM_SD_FIRST=1`, `PF_BOOT0_ARM_PIN`, `PF_BOOT0_PIN`, and
`PF_SD_ENV_VERIFIED` are test-only. Production ignores them.

## Record: what was measured

The owner measured a frame on 2026-12-01 between 9:54 and 9:56 PM
America/Phoenix (MST). The installer SD card booted the #103 image
(build `PF_BUILD_SHA` `64547447e945b8293e88ee608584e0201e1c50b0`, tree
identical to main `0687c84ebacefbf475b7cc52387e6667e1a2de4c`,
`SOURCE_DATE_EPOCH=1796118592`, `PF_EMMC_TARGET=install`,
`PF_EMMC_BOOT0=uboot`).

The SD FAT report partition (p4, PFREPORT) was mounted at `/report` on
the frame (vfat). It held `uboot.env` of 65536 bytes. The sha256 of
that file is
`357b4f73751f1664a8b61ebefebb8b1cd0bc226859ac134de8eb7d428bdb23e8`,
which matches the packed p4 env from the #103 image build.

The file was copied off the frame into a stand-in directory (a
read-only pull). On the host, `tools/frame/measure-sd-env.sh` was run
against that stand-in. It exited 0 and printed:

```text
RESULT sd-env-location=<standin>/uboot.env size=65536 crc=ok name=uboot.env
```

eMMC sysfs ro flags were 1 for the user area, boot0, and boot1. Nothing
was written to the frame. The measurement did not run `fw_setenv` or
`saveenv`.

Evidence stays with the owner's frame logs: the owner's
sd-env-measure/boot2 log directory, `RESULT.txt`, and the measurement
notes.

The committed file is a regular file with these four lines and no
others:

```text
name=uboot.env
size=65536
crc=ok
measured_by=owner
```

`name` and `size` match that RESULT line and
`image/installer/lib/sd-fw_env.config`.

The record states this location was observed through a stand-in copy
of the frame's p4 file. A U-Boot UART log of the FAT load during boot
was not available, so the U-Boot-side load of that file is still not
independently captured.

`gen.sh` packs the file to `/usr/lib/pf1007/sd-env.verified` when it
is a regular file. `image/initramfs/list.txt.in` does not name the
record. The pack line is added only by `gen.sh`. The SD env config is
a different file: `list.txt.in` packs
`image/installer/lib/sd-fw_env.config` at
`/usr/lib/pf1007/installer/lib/sd-fw_env.config`. Production reads that
path and does not fall back to a source tree.

## Status tool

```sh
tools/emmc-arming-status.sh <uInitrd> [p1-dir]
```

Read-only. Unpacks that uInitrd and sources the packed installer helpers
with `ROOT` unset and `PATH` limited to the busybox applets enabled in
`image/initramfs/busybox.config`. It does not copy files out of the
source tree. Writes nothing in the tree. Prints five lines:

```text
sd_env_record=absent|invalid|ok
boot0_pin=ok|mismatch
brom_proof_producer=runtime
ARMING_DANGEROUS=0|1
rw_release=kernel-one-way
```

`brom_proof_producer=runtime` is static. This tree contains the runtime
producer. The tool does not inspect a boot. `rw_release=kernel-one-way`
is also static. The tool does not read a device or a sysfs knob.

Exit 0 unless the tool itself errors. A uInitrd packed from this tree
prints `sd_env_record=ok`, `boot0_pin=ok`, `brom_proof_producer=runtime`,
`ARMING_DANGEROUS=1`, and `rw_release=kernel-one-way`. When a p1 directory
is passed, the tool also requires `VERSION`, `u-boot-emmc.bin`, and a
raw 32-byte `boot0.sha256` whose digest matches that binary and the
committed pin.

`ARMING_DANGEROUS=1` means the record and pin both match. It does not
mean a user-area write will proceed. The proof can still fail, and the
kernel release below is a separate check.

## Clean-build hashes

When taking the record commit, rebuild under `umask 022` and `umask 002`
and confirm the image hashes match. This document does not record those
hashes.

## Trust boundary

The installer boot loads `sun8i-a33-pf1007-installer-ro.dtb`, so mmc2
stays `pf1007,force-ro`. U-Boot always loads that DTB. It does not
select the read-write DTB. U-Boot cannot verify the arming record (only
inside the uInitrd cpio) or the pin (any reference would be another
card file).

A write to the main user area is possible only after the kernel accepts
a store of `release` on `/sys/block/$PF_EMMC_NAME/pf1007_release`. The
kernel allows that store only when all of these hold:

- The host device tree has `pf1007,force-ro`.
- The attribute is the main user area. It is hidden on boot0, boot1,
  and RPMB.
- The writer is root and has `CAP_SYS_ADMIN`.
- The buffer is `release`, or `release` plus one newline.
- The kernel command line has exactly one `pf_firstboot=auto`, exactly
  one `pf_uboot_bootdev=0`, and exactly one `pf_uboot_script=mmc:0`.
- This card has not already released. The commit is one atomic swap
  on that card's main `mmc_blk_data`. A second store on that card
  returns `-EALREADY` and changes nothing.

The flag is memory only, one per card, on that card's main
`mmc_blk_data`. It is not a module-global flag and it is not stored
on the card or the eMMC. Nothing stores 0 after allocation. A new
probe starts closed. The next boot starts closed.

These stay blocked on a force-ro host after a release: boot0, boot1,
RPMB, `MMC_IOC_CMD`, `MMC_IOC_MULTI_CMD`, and `power_ro_lock`.
`force_ro=0` stays blocked on the boot areas, and on the main area
until that release.

The installer writes the knob only on the production user-area path,
after `pf_emmc_user_path` (record, pin, runtime proof, and node
identity) and before the first write. If the knob already reads `rw`
in this boot, it does not write again. A failed check leaves the knob
unchanged and does not write the user area.

In production the installer ignores `PF_EMMC_BOOT0`, `PF_BUILDINFO`,
`PF_SD_FW_ENV_CONFIG`, and `PF_INSTALLER_ROOT` from the environment,
and `/init` unsets them before the installer runs. The boot0 mode comes
only from the packed `/etc/pf1007-build` in the initramfs, not from the
boot-partition `BUILDINFO`. A missing packed file means `uboot`, which
requires the runtime proof. The kernel splits its command line on space,
tab, and newline, and a standalone `--` ends the scan.

Standalone, eMMC, and FEL boots lack those three command-line tokens,
so the kernel refuses the store. The standalone DTB leaves mmc2
disabled. On the installer boot the only userspace is init's fixed
script, its fixed watchdog loops, and the installer. There is no
network and no login.

Anyone who can edit the SD card can forge the command-line tokens, the
arming record, and the installer. There is no signature. The tokens
are evidence of how this boot was started, not authentication. A
dev-console build (`PF_DEV_CONSOLE=1`, not a release build) exposes a
root shell that could write the knob.

kexec into the read-write DTB, a two-boot environment request, and a
device-tree overlay are not implemented.

## Still open

- The read-write DTB is not selected. U-Boot always loads
  `sun8i-a33-pf1007-installer-ro.dtb`. The main user area opens for the
  rest of that installer boot only through the kernel release above.
- The runtime proof is one boot. It does not show that the BROM prefers
  the SD card on the next boot, or after boot0 or user-area contents
  change. It does not show that the card stays inserted. `boot.scr` is
  not signed.
- A U-Boot UART log of the FAT load of `uboot.env` during boot. The
  measurement above used a stand-in copy of the frame's p4 file.
- Frame test of option A. Linux never writes hardware boot0.
