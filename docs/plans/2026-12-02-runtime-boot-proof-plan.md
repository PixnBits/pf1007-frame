# Runtime SD-boot proof

## Decision

Production `pf_emmc_proof` derives proof from this boot. A pre-existing
`p1/firstboot/brom-sd-first` file is not proof, alone or with other
evidence. Test mode still accepts `PF_BROM_SD_FIRST=1` and that marker.

Evidence, all required:

- Exactly one `pf_uboot_bootdev=` token on the kernel command line, value `0`.
- Exactly one `pf_uboot_script=` token, value `mmc:0`.
- `PF_SD_NAME` is `mmcblkN`, its sysfs type is `SD`, and the device link
  canonical path contains `1c0f000.mmc` and not `1c11000.mmc` or
  `1c10000.mmc`. `PF_EMMC_NAME`, when set, differs from `PF_SD_NAME`.
- `$(pf_proc)/mounts` lists `${PF_SD_DEV}p1` at `$PF_P1`.

`boot.cmd` appends those two tokens on the firstboot bootargs only.
`/init` unsets `PF_PROC`. The status tool prints `brom_proof_producer=runtime`.
`ARMING_DANGEROUS` stays record and pin. The installer DTB stays
`installer-ro`. No `pf_emmc_boot0` assignment.

## Out of scope

Choosing `installer-rw.dtb`, kernel force-ro release, kexec, env writes,
eFuses, keys, image builds, and the full mutation suite.

## Tests

`tests/installer/test_emmc_boot_proof.sh` covers the good path, marker
rejection, bad tokens, sysfs, mount, the env shortcut in production, the
user-path gate, and the boot0 step. Production callers that used the
marker as proof plant cmdline, sysfs, and mounts instead.
