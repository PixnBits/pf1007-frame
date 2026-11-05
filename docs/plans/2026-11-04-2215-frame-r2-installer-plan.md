# Frame r2 installer (PR #70)

## Goal
Fix Frame r2 blocking and required findings on the first-boot installer: label-id LE, p3 resume must not reformat, boot0/boot1 block backup, EXIT trap, pinned placeholders, sd.img inode pin, and the listed minors. Unknown-hash remains warn-and-continue.

## Wrong if
Any path writes the eMMC or a block device as a write target. Resume mkfs's existing p3 because `/backup` is missing. `PF_LABEL_ID_LE` disagrees with sfdisk `label-id: 0x50f10071` bytes `71 00 f1 50`. Default `frame` / `frame-dev` / image packaging needs DESIGN_DIR or host Pillow. `known-failing.txt` or `_test_` counts grow. Secrets, live MACs, vendor firmware, or host paths land in commits.

## Units

| ID | What | Files |
|---|---|---|
| B1 | Shared MBR constants + sfdisk script; `PF_LABEL_ID_LE=7100f150`; fixture uses sfdisk | `image/installer/lib/mbr-layout.env`, `layout.sh`, `image/mk-sd-image.sh`, `tests/installer/lib.sh`, `test_layout_mbr_match.sh` |
| B2 | mkfs p3 only on empty→written; resume mounts or `pf_die` E-07; never `[ ! -d mountpoint ]` | `layout.sh`, `test_resume.sh` / `test_p3_resume.sh` |
| B3 | `pf_readable_backup_src`: file or allowed block; test seam | `backup.sh`, `space.sh`, `test_boot_block_backup.sh` |
| B4 | EXIT trap → error screen; `PF_DIED` flag; fault seams | `pf-firstboot.sh`, `common.sh`, `test_exit_trap.sh` |
| REPRO | Commit JPEGs + standin RGB.z; Pillow-free embed; Makefile deps | `assets/screen-photos/`, `assets/standin/`, `tools/embed_*.py`, `Makefile`, `tools/check_placeholders.sh` |
| SD | Stage `touch -d @SDE` + `chown 0:0`; debugfs inode pin if needed | `image/mk-sd-image.sh`, `docs/BUILD-IMAGE.md` |
| MIN | Extract from p3 gz; warn count once; call `pf_assert_no_wifi`; target allowlist; E-11/E-12 rows; dd-ro digits | `extract.sh`, `pf-firstboot.sh`, `test_errors.sh`, `test_unknown_hash.sh`, `test_dd_ro.sh`, `test_emmc_target.sh` |
| MUT | New anchors; keep all existing caught | `tools/check_installer_mutations.sh` |

## Test scenarios
- sfdisk MBR `pf_mbr_id` == `PF_LABEL_ID_LE`; `pf_layout_ok_release` succeeds; flip to `71f10050` caught
- Resume with `PF_P3` unset: backup + `backup.done` survive; missing mountpoint does not mkfs; restore `[ ! -d /backup ]` mkfs trigger caught
- Block-seam boot0/boot1 copied; `[ -f ]`-only caught
- mount/ENOSPC/mke2fs unhandled fail → E-code on screen; remove trap caught
- `DESIGN_DIR=/nonexistent` embed from assets (no Pillow)
- Extract default uses backup gz; `PF_EXTRACT_MODE=real` kept; `PF_FW_WARN` matches one file; wipe target dies; junk skip/count dies; E-11/E-12 on screen

## Risks
- dash has no ERR trap: EXIT only must be enough (`set -e`)
- Production extract gunzip of the user area needs SD space; work image on p3
- sd.img ctime is not settable by `touch`; debugfs post-pass in the image docker
- Host `/backup` must never be created; tests use `PF_BACKUP_MP` under `$T`
