# eMMC production arming (record + pin)

The sections above the follow-up describe the plan before the record commit. The record is now committed. See [Follow-up: record commit (2026-12-01)](#follow-up-record-commit-2026-12-01).

## Goal

Wire everything the production installer needs to run eMMC install steps 1–7 (ending in the boot0 one-shot request), except committing `image/installer/lib/sd-env.verified`. Without that file the tree stays UNARMED (`tools/emmc-arming-status.sh` prints `ARMING_DANGEROUS=0`) and production refuses every eMMC write.

## Wrong if

A real block device or `/dev` node is opened for write. `sd-env.verified` is created in the tree. Tests or docs assign `pf_emmc_boot0` / `pf_emmc_boot0_request`. `saveenv` / `fw_setenv` / eFuses / keys appear. The boot0 pin hash changes. `image/initramfs/init`, `mkrd-blind.sh`, `tests/known-failing.txt`, `tests/visual-diff-allow.txt`, `image/uboot/boot0.sha256`, or `third_party` are edited. This worktree is committed or pushed. Full `make test`, image builds, or the full mutation suite run here.

## Decisions (session-settled)

- D1. `pf_emmc_arming_allowed` is true only when `pf_emmc_sd_env_verified` AND `pf_emmc_boot0_pin_armed`. The expected pin is `PF_EMMC_ARM_BOOT0_SHA256` (the committed boot0 pin). `PF_BOOT0_ARM_PIN` (64 hex) is honoured only when `pf_is_test`.
- D2. `pf_emmc_boot0_pin_armed` reads the same pin file as `pf_emmc_boot0_external_match` (test: `PF_BOOT0_PIN`; production: parent of `$PF_LIB` when it ends in `/installer/lib`, else `$PF_LIB/boot0.sha256`). Refuse symlink / non-regular. Accept 64 hex plus optional trailing whitespace, or raw 32 bytes; normalise to lowercase hex.
- D3. Production `pf_emmc_user_path` (when not `pf_is_test`) refuses unless armed, refuses unless the BROM SD-first proof holds or the boot0 mode is skip, and binds only `PF_EMMC_DEV` when it equals `/dev/$PF_EMMC_NAME`, the name is `mmcblkN` (not boot/rpmb/partition, not `PF_SD_NAME`), the node is not a symlink, it is a block device, `pf_emmc_user_rdev` succeeds, and `pf_emmc_path_nosym` passes. Bind exports `PF_EMMC_BIND_PATH` / `DEV` / `INO` / `RDEV`. The test-mode branch is unchanged and clears `PF_EMMC_BIND_RDEV`.
- D4. `pf_emmc_dd_once` passes `rdev=$PF_EMMC_BIND_RDEV` when that bind is set. It does not re-stat. Test-mode file writes omit `rdev=` (pf-ofd-dd rejects rdev on a regular file).
- D5. `PF_BROM_SD_FIRST=1` is honoured only when `pf_is_test`. Production keeps only the marker-file proof. There is no production producer for that marker.
- D6. `tools/emmc-arming-status.sh` is read-only. It stages a device-shaped layout in mktemp, sources the real `emmc-write.sh` with `PF_INSTALLER_TEST` unset, and prints four lines. Exit 0 unless the tool itself errors. It never writes in the tree.
- D7. This tree still does not contain `sd-env.verified`. Arming stays false until the owner commits that file from a real RESULT line (`docs/SD-ENV-MEASURE.md`). Even after that commit, production user-area write stays refused until a brom-sd-first producer exists or the mode is skip.

## Units

### U1. Arming predicate (record AND pin)

Files: `image/installer/lib/emmc-write.sh`, `tests/emmc/lib.sh`.
Tests: `tests/emmc/test_arming_requires_record_and_pin.sh`; existing `test_sd_env_arming.sh` still kills `sd-env-arming-true`.

### U2. Production user-path allow + dd_once rdev + proof hardening

Files: `image/installer/lib/emmc-write.sh`.
Tests: `tests/installer/test_emmc_prod_gate.sh`; U1 log text in `test_emmc_path_gate.sh`; tripwire / never-list / block-whitelist stay green.

### U3. Status tool

Files: `tools/emmc-arming-status.sh`.
Tests: `tests/emmc/test_arming_status.sh`.

### U4. Mutants, Makefile, docs, lesson

Files: `tools/check_installer_mutations.sh`, `Makefile`, `docs/EMMC-ARMING.md`, `docs/EMMC-INSTALL.md`, `docs/EMMC-UBOOT-CONTRACT.md`, `docs/SD-ENV-MEASURE.md`, this plan, `~/.grok/lessons/pf1007-frame/sd-env-arming-and-measure.md`.

## Tests (fail on unmodified code, then pass)

- No record + real pin → arming false; record + real pin → true; record + other hash or pin symlink → false.
- Production ignores `PF_BOOT0_ARM_PIN` and `PF_SD_ENV_VERIFIED`; test mode honours `PF_BOOT0_ARM_PIN`.
- Constant equals `image/uboot/boot0.sha256` and the pin in `BOOT0-PIN.md`.
- Real tree status: `sd_env_record=absent`, `ARMING_DANGEROUS=0`. Fixture copy with a valid record → `1`; altered pin or invalid record → `0`.
- Production user-path: unarmed → `not armed`; armed + no proof + uboot → refuse; `PF_BROM_SD_FIRST=1` alone does not count; regular file / symlink / `/dev/null` / name mismatch / boot0/rpmb/partition → refuse. Stub rdev/block shows `PF_EMMC_BIND_RDEV` and `rdev=` on a fake ofd. Never a real device.

## Mutants (must be killed)

`arming-ignores-pin`, `arming-ignores-record`, `prod-honours-arm-pin`, `prod-skip-arming`, `prod-skip-proof`, `prod-accept-nonblock`, `prod-skip-name`, `dd-once-drop-rdev`, `brom-env-prod`, `status-always-0`, `status-always-1`, plus the existing `sd-env-*`, `boot0-*`, `emmc-path-*` mutants that touch the edited code.

## Out of scope

Committing `sd-env.verified` was out of scope for the work above. A production brom-sd-first producer. Image builds. Full `make test`. Git commit/push.

## Follow-up: record commit (2026-12-01)

The owner measured the SD FAT env on a frame and the record `image/installer/lib/sd-env.verified` is now in the tree (four lines, mode 644). D7's "this tree still does not contain the record" is superseded. `tools/emmc-arming-status.sh` prints `sd_env_record=ok`, `boot0_pin=ok`, `ARMING_DANGEROUS=1`. Production `gen.sh` packs the file. `list.txt.in` does not name it. Tests that need the record absent use a fixture copy under mktemp and do not edit the committed file. Production user-area write stays refused: nothing produces the brom-sd-first marker. The U-Boot UART log of the FAT load is still not captured. Facts are in `docs/SD-ENV-MEASURE.md` and `docs/EMMC-ARMING.md`.
