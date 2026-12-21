# eMMC boot0 wiring (out-of-band pin, unarmed option A, env/net)

Later, on 2026-12-01, the owner committed `image/installer/lib/sd-env.verified`. Sentences below that say the file is absent, or that the initramfs list omits it, describe the tree this plan was written against. Production `gen.sh` now packs the file. See `docs/EMMC-ARMING.md`.

## Goal
Commit an out-of-band SHA-256 pin of a commit-independent eMMC U-Boot binary; ship that pin (not a self-hash) into the installer; implement the documented option A boot0 step while every write stays unarmed; stop a stored MMC env from overriding the built-in bootcmd; drop unused net boot commands from the eMMC fragment.

## Wrong if
Linux writes boot0/boot1/RPMB/EXT_CSD or any `/dev/mmcblk*`/`/dev/sd*`. `pf_emmc_boot0` is set anywhere that runs. The SD `u-boot-sunxi-with-spl.bin` bytes change for the same `PF_BUILD_SHA`. The shipped `/usr/lib/pf1007/boot0.sha256` is derived from the same-run binary. A production writer for `brom-sd-first` appears. Shared U-Boot sources/patches change the SD object files. `image/initramfs/init`, `mkrd-blind.sh`, `tests/known-failing.txt`, `tests/visual-diff-allow.txt` are edited. The tree is committed or pushed. Full `make test` or `make image-initramfs` runs here.

## Decisions (session-settled)

### D1. eMMC epoch is a committed integer
`image/uboot/emmc-epoch.txt` is `1759708800` (2025-10-06T00:00:00Z, v2025.10 release day). Only the eMMC `make` in `ubuild-inner.sh` overrides `SOURCE_DATE_EPOCH` and `KBUILD_BUILD_TIMESTAMP` from that file. The SD build keeps `image/common.sh` epoch handling. If U-Boot still embeds another clock (version string, `U_BOOT_DATE`/`TIME`/`TZ`/`EPOCH` beyond those two env vars), pin those too and list them in `BOOT0-PIN.md`.

### D2. Pin format
`image/uboot/boot0.sha256` is 64 lowercase hex digits plus a newline, produced by a real `make image-uboot` under this task. `PF_BOOT0_REPIN=1` prints the new hash and exits non-zero without writing the pin. After the eMMC binary is built, `ubuild-inner.sh` fails closed if the hash does not match (missing/symlink/short/non-hex/uppercase/whitespace all fail). Stamp inputs include `boot0.sha256`, `emmc-epoch.txt`, and any new eMMC-only header. `BOOT0-PIN.md` is the reviewer re-derive recipe; updating the pin needs review.

### D3. gen.sh derives the packed pin from the committed file
When `PF_REQUIRE_REAL_UBOOT_EMMC=1`, the built `u-boot-emmc.bin` must equal the committed pin and the shipped raw 32-byte `/usr/lib/pf1007/boot0.sha256` is decoded from that committed hex file. Flag unset keeps the fixture `pin-boot0.sh` self-hash. `emmc-payload.sh` already accepts 32 raw or 64 hex; keep that. The fixture-leak "synthetic accepted when flag=1" case must fail unless the synthetic hash equals the committed pin.

### D4. Stored env cannot override bootcmd (SOFT-1)
Mechanism: `CONFIG_ENV_WRITEABLE_LIST=y` plus `CFG_ENV_FLAGS_LIST_STATIC` via `-include image/uboot/emmc-env-flags.h` on eMMC `KCFLAGS` only (new file, no U-Boot source patch, SD `.bin` unchanged). Static list: `boot_slot:sw`, `bootcount:sw`, `upgrade_available:sw`, `rollback:sw`. Do not list `bootcmd`, `bootlimit`, `altbootcmd`, `pf_try`. Proven by source: `env_load` loads default first; MMC import uses `H_EXTERNAL`; `env_flags_validate` rejects `H_EXTERNAL` unless `ENV_FLAGS_VARACCESS_WRITEABLE`; CLI `setenv` is `H_INTERACTIVE`/`H_PROGRAMMATIC` so unlisted names still work from `boot-emmc.cmd`; `fw_setenv` is a separate `tools/env` binary. Kconfig help is stronger than the implementation; docs say so. Checkers fail if the mechanism is missing or `bootcmd` is writeable from stored env.

### D5. Net commands off (NIT-3)
Turn off `CONFIG_CMD_PXE`, `CONFIG_CMD_BOOTP`, `CONFIG_CMD_TFTPBOOT`, `CONFIG_CMD_DHCP`, `CONFIG_CMD_NET`, `CONFIG_CMD_NFS` (and dependants that then go unused) in `emmc.config` only. `BOOTENV` in `sunxi-common.h` still emits `boot_targets`; do not patch shared headers. After the first post-change eMMC build, `check-emmc-env.sh` asserts the exact remaining `boot_targets` value and forbids `pxe`/`dhcp`/`tftp`/`usb`/`sd` entries. `fel` may remain. Predicted: `fel mmc_auto ` (trailing space); freeze the real compiled value. `check-emmc-spl.py` 0x2000 alignment stays.

### D6. Option A boot0, still unarmed
Linux never writes boot0/boot1/RPMB/EXT_CSD. `pf_emmc_step_boot0` on the non-test path: re-verify staged `install/boot0.bin` against both pins; call one small `pf_emmc_boot0_request` that writes only a regular SD env file (`$PF_P1/uboot.env` by default, `env_t` CRC32 + `ENV_SIZE-4` data, sunxi FAT `ENV_SIZE` 0x10000, not redundant); record `install.boot0.req`; reboot. Resume (E-24): flag cleared else E-23; read-only hardware boot0 readback against the pin; `step_end`. Proof gate (`pf_emmc_proof` / `brom-sd-first`) stays in front; no production producer for that marker. User-area write path (`pf_emmc_user_path` / `pf_refuse_node`) is unchanged. SD env location is G8 unmeasured (`ENV_IS_IN_FAT`, file `uboot.env`, interface `mmc`, device `:auto`); implement for that and document frame-untested. Test double: existing `PF_EMMC_BOOT0_SIM` still runs in-process, then clears the flag in the env file, readback, kill7. Production (`PF_INSTALLER_TEST` unset) still cannot reach a device write. `pf_emmc_boot0_request` writes only a regular file, never a device node.

### D7. Build budget
At most three `make image-uboot` runs:
1. Baseline at `343f892` before any binary-affecting code, record SD and eMMC hashes.
2. After changes with `PF_BOOT0_REPIN=1`, capture the new eMMC hash, confirm SD hash equals baseline for the same `PF_BUILD_SHA`.
3. Different `PF_BUILD_SHA`, confirm eMMC hash equals the committed pin.

Optional sandbox (`tests/uboot/test_emmc_env_override_sandbox.sh`) is not in `make test`; skip-clean (exit 0 + SKIP line) when docker/image is unavailable.

## Units

### U1. Reproducible eMMC binary + committed pin
Files: `image/uboot/emmc-epoch.txt`, `image/uboot/boot0.sha256`, `image/uboot/BOOT0-PIN.md`, `image/ubuild.sh`, `image/ubuild-inner.sh`, `image/initramfs/gen.sh`, `image/uboot/PROVENANCE.md`.
Depends: baseline build 1.
Tests: two `PF_BUILD_SHA` values produce the same `u-boot-emmc.bin`; pin well-formed; mismatch/missing/symlink/short/non-hex/uppercase/whitespace fail; `PF_BOOT0_REPIN=1` prints hash and exits 1 without writing; flag=1 ships committed pin as raw 32 bytes; flag unset keeps fixture; `tests/emmc/test_boot0_pin.sh` and `tests/installer/test_boot0_pin_ship.sh` green; packed pin comes from the committed file.

### U2. WRITEABLE_LIST + net-off + checkers
Files: `image/uboot/emmc.config`, `image/uboot/emmc-env-flags.h`, `image/uboot/check-emmc-config.sh`, `image/uboot/check-emmc-env.sh`, `image/ubuild-inner.sh` (eMMC `KCFLAGS -include`), `tests/uboot/*`, `tests/check_uboot_backup_defconfig.sh` (stricter checker on real merged `.config`).
Depends: D4, D5.
Tests: required-on `CONFIG_ENV_WRITEABLE_LIST`; required-off each net command (each re-enabled fails); exact `boot_targets`; `bootcmd` not in the static flags list; mutation cases for each new guard; optional sandbox skip-clean.

### U3. Unarmed option A boot0 step
Files: `image/installer/lib/emmc-write.sh`, `tests/emmc/test_install_resume.sh`, `tests/emmc/test_install_errors.sh`, `tests/emmc/test_no_never_list.sh`, `tests/installer/test_emmc_path_gate.sh` (U9 still E-23, no env write), plus a production-cannot-run assertion.
Depends: U1 (pins exist for re-verify).
Tests: request writes only the SD env file; wrong pin → E-20/E-23 and no request; missing proof → E-23 and no request; resume with flag cleared + good readback completes; flag still set or readback mismatch → E-23; kill-and-resume at the new points; `PF_INSTALLER_TEST` unset refuses the write path; tripwire: no new path writes `mmcblk*boot*`/`rpmb`/`force_ro`/`extcsd`.

### U4. Mutants, Makefile, docs
Files: `tools/check_installer_mutations.sh`, `tools/check_image_gate_mutations.sh` (boot0-real-uboot + pin-from-committed-file), `Makefile` (wire new tests next to existing uboot tests), `docs/EMMC-UBOOT-CONTRACT.md`, `docs/EMMC-INSTALL.md`, this plan, `image/uboot/PROVENANCE.md`.
Tests: each new guard has a mutant that is caught; `tools/check_installer_mutations.sh` once at the end.

## Open (stay open)
- Production producer for `brom-sd-first` / `pf_emmc_proof`.
- Frame measurement of SD FAT env file name/location (G8).
- Frame test of option A one-shot and of WRITEABLE_LIST vs a hostile stored env.
- Sandbox proof of env-import semantics is optional and not a frame result.

## Verification allowed here
New/changed tests, shellcheck if present, `tests/check_uboot_backup_defconfig.sh`, `tests/emmc/*.sh`, `tests/installer/test_boot0_pin_ship.sh`, `tools/check_installer_mutations.sh` once last, `make image-uboot` as D7. No `make test`. No `make image-initramfs`.

## r1 — flag unreachable, measure-only, arming blocked

### Goal
The one-shot flag stays unreachable while eMMC write is unarmed. Add a read-only measurement tool for a later owner-run frame check, and a fail-closed arming gate that stays false until that measurement is committed. No production writer for the flag or for `brom-sd-first`.

### Wrong if
Any test, script, or device action stores the flag outside one labelled fixture under `mktemp` with `PF_INSTALLER_TEST=1`. The measurement script writes, mounts, or opens a block device. `image/installer/lib/sd-env.verified` exists in this tree. A production path can arm a user-area write or the one-shot request without `pf_emmc_arming_allowed`. Docs claim the SD env location was measured or that arming is possible.

### Decisions
- D8. The payload builder prints bytes and does not create the env file. The only source assignment of the flag is that builder. Storing the blob requires `pf_emmc_arming_allowed`, which is false unless `pf_emmc_sd_env_verified`.
- D9. `pf_emmc_step_boot0`'s request branch checks the verification gate before any request, marker, or reboot. Failure is E-23 `sd env unverified`. Resume does not request.
- D10. The record is a regular file, not a symlink: `name`, `size`, `crc=ok`, `measured_by=owner`, and the name and decimal size match `sd-fw_env.config`. Production path is `$PF_LIB/sd-env.verified`, or the parent of `$PF_LIB` when `$PF_LIB` ends in `/installer/lib` (same shape as the boot0 pin). `PF_SD_ENV_VERIFIED` is honored only when `pf_is_test`.
- D11. `pf_emmc_arming_allowed` is the only predicate a future production allow may call. Today `pf_emmc_user_path` still refuses every path when not a test, and its comment names that predicate.
- D12. `gen.sh` packs `/usr/lib/pf1007/sd-env.verified` only when `image/installer/lib/sd-env.verified` is a regular file. It was not packed when this plan was written. The file is now committed, and a production `gen.sh` packs it.
- D13. `tools/frame/measure-sd-env.sh` is read-only and was not run by this plan. The owner later ran it, with an explicit yes, and committed the record from the RESULT line. Agents do not run it. See `docs/SD-ENV-MEASURE.md`.

### Units
- U5. Audit and unreachability: static scan plus a production stub that fails if the setter is called. One labelled fixture serialisation. Bad paths use the path check, not the setter.
- U6. Measurement script, doc, fixture tests, mutants for each refuse and parse guard.
- U7. Verification gate, arming predicate, pack rule, tests, mutants.

### Tests
Fixture trees only. Production (`PF_INSTALLER_TEST` unset, record absent from the staged `PF_LIB`) never calls the setter from `target_apply` or step 7. Gate rejects missing, symlink, empty, extra keys, bad crc, wrong measured_by, name mismatch, size mismatch, and a test override used outside test mode. `PF_SD_ENV_VERIFIED` passes only in test mode. A regular record at the production path passes in any mode. The committed file is `image/installer/lib/sd-env.verified`. `list.txt.in` still does not name it; `gen.sh` adds the pack line when the file is a regular non-symlink. Measurement fixtures cover good CRC, bad CRC, wrong size, missing file, symlink, `/dev`, and a block-device-like directory, plus an unchanged tree hash.

### Open (stay open)
- No production producer for `brom-sd-first`.
- The SD env location was measured on 2026-12-01 through a stand-in copy of the frame's p4 file, and the record is committed. A U-Boot UART log of the FAT load is still open. See `docs/EMMC-ARMING.md`.
- Frame test of option A and of WRITEABLE_LIST is still open.
- `sd-fw_env.config` is not in the initramfs list. The request fails closed without it. Packing it is out of this round.

Later plans that touch the measurement walk, the arming mutants, or the pack source column should read `~/.grok/lessons/pf1007-frame/sd-env-arming-and-measure.md`.
