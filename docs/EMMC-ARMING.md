# eMMC production arming

`image/installer/lib/sd-env.verified` is committed. It is a regular
file, mode 644, with the four lines in
[Record: what was measured](#record-what-was-measured).
`tools/emmc-arming-status.sh` on this tree prints `sd_env_record=ok`,
`boot0_pin=ok`, `brom_proof_producer=none`, and `ARMING_DANGEROUS=1`.

Arming is that record and the boot0 pin. A production user-area write
also requires the BROM SD-first proof marker
(`p1/firstboot/brom-sd-first` containing `sd-before-emmc`) or boot0
mode `skip`. Nothing in this tree produces that marker, so production
still refuses every eMMC write.

## What arms

`pf_emmc_arming_allowed` is true only when both hold:

1. The SD env verification record is present and valid: four lines,
   `name` and decimal `size` matching `image/installer/lib/sd-fw_env.config`,
   `crc=ok`, `measured_by=owner`. See [SD-ENV-MEASURE.md](SD-ENV-MEASURE.md).
2. The boot0 pin file matches `PF_EMMC_ARM_BOOT0_SHA256`
   (`image/uboot/boot0.sha256`, also listed in
   [BOOT0-PIN.md](../image/uboot/BOOT0-PIN.md)). On the device that file is
   `/usr/lib/pf1007/boot0.sha256`.

A production user-area write also needs the BROM SD-first proof marker
(`p1/firstboot/brom-sd-first` containing `sd-before-emmc`) or boot0 mode
`skip`. There is no production producer for that marker. Do not invent
one.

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
brom_proof_producer=none
ARMING_DANGEROUS=0|1
```

Exit 0 unless the tool itself errors. This tree prints
`sd_env_record=ok`, `boot0_pin=ok`, and `ARMING_DANGEROUS=1`.

`ARMING_DANGEROUS=1` means the record and pin both match. It does not
mean a user-area write will proceed. The proof marker still has no
production producer, so production user-area write stays refused until
one exists or the mode is skip.

## Clean-build hashes

When taking the record commit, rebuild under `umask 022` and `umask 002`
and confirm the image hashes match. This document does not record those
hashes.

## Still open

- No production producer of the `brom-sd-first` marker. Production
  user-area write stays refused until one exists or `PF_EMMC_BOOT0=skip`.
- A U-Boot UART log of the FAT load of `uboot.env` during boot. The
  measurement above used a stand-in copy of the frame's p4 file.
- Frame test of option A. Linux never writes hardware boot0.
