# eMMC production arming

This tree stays UNARMED. `image/installer/lib/sd-env.verified` is not in
the tree. `tools/emmc-arming-status.sh` prints `ARMING_DANGEROUS=0`.
Production refuses every eMMC write.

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

## Placeholder: commit the record

Do not invent the file. After a real `tools/frame/measure-sd-env.sh`
RESULT line ([SD-ENV-MEASURE.md](SD-ENV-MEASURE.md)), the owner commits
`image/installer/lib/sd-env.verified` as a regular file with these four
lines and no others:

```text
name=uboot.env
size=65536
crc=ok
measured_by=owner
```

`name` and `size` must match that RESULT line and
`image/installer/lib/sd-fw_env.config`.

That commit is a later change. It is not part of this tree.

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

Exit 0 unless the tool itself errors. Expect `ARMING_DANGEROUS=1` only
after the record commit above. This tree prints `ARMING_DANGEROUS=0`
and `sd_env_record=absent`.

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
- Frame measurement of the SD FAT env file ([SD-ENV-MEASURE.md](SD-ENV-MEASURE.md)).
- Frame test of option A. Linux never writes hardware boot0.
