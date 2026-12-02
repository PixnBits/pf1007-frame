# eMMC production arming

`image/installer/lib/sd-env.verified` is committed. It is a regular
file, mode 644, with the four lines in
[Record: what was measured](#record-what-was-measured).
`tools/emmc-arming-status.sh` on this tree prints `sd_env_record=ok`,
`boot0_pin=ok`, `brom_proof_producer=runtime`, and `ARMING_DANGEROUS=1`.

Arming is that record and the boot0 pin. A production user-area write
also requires the runtime SD-boot proof (or boot0 mode `skip`). The
proof is derived from this boot's command line, the SD sysfs host, and
the p1 mount. A `p1/firstboot/brom-sd-first` file is not proof. The
installer boot still loads the read-only DTB, so the kernel still
refuses an eMMC write. See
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
is a regular file. `image/initramfs/list.txt.in` does not name it.
The pack line is added only by `gen.sh`.

## Status tool

```sh
tools/emmc-arming-status.sh [repo-root]
```

Read-only. Stages a device-shaped layout in mktemp and sources the real
installer helpers. Writes nothing in the tree. Prints four lines:

```text
sd_env_record=absent|invalid|ok
boot0_pin=ok|mismatch
brom_proof_producer=runtime
ARMING_DANGEROUS=0|1
```

`brom_proof_producer=runtime` is static. This tree contains the runtime
producer. The tool does not inspect a boot.

Exit 0 unless the tool itself errors. This tree prints
`sd_env_record=ok`, `boot0_pin=ok`, `brom_proof_producer=runtime`, and
`ARMING_DANGEROUS=1`.

`ARMING_DANGEROUS=1` means the record and pin both match. It does not
mean a user-area write will proceed. The proof can still fail, and the
installer boot still loads the read-only DTB.

## Clean-build hashes

When taking the record commit, rebuild under `umask 022` and `umask 002`
and confirm the image hashes match. This document does not record those
hashes.

## Still open

- The read-write DTB is not selected. The installer boot always loads
  `sun8i-a33-pf1007-installer-ro.dtb`, so mmc2 stays `pf1007,force-ro`
  and no eMMC write can succeed yet. U-Boot cannot verify the arming
  record (only inside the uInitrd cpio) or the pin (any reference would
  be another card file). Fail closed: U-Boot always loads the read-only
  DTB. The choices, not implemented here, are: a kernel one-way release
  of `pf1007,force-ro` after the installer's checks (recommended); kexec
  into the read-write DTB; a two-boot environment request (needs an
  environment write; not recommended); a device-tree overlay (not
  recommended).
- The runtime proof is one boot. It does not show that the BROM prefers
  the SD card on the next boot, or after boot0 or user-area contents
  change. It does not show that the card stays inserted. `boot.scr` is
  not signed.
- A U-Boot UART log of the FAT load of `uboot.env` during boot. The
  measurement above used a stand-in copy of the frame's p4 file.
- Frame test of option A. Linux never writes hardware boot0.
