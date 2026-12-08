# Error subcodes (item 6)

## Goal

Every production `pf_die` / `pf_emmc_fail` / `pf_fw_show_error` call site
carries a stable subcode `E-NN.MM`. The badge, the QR payload, and
`report.txt` `error=` show that same code. One table maps code to check
name. Numbers are never reused.

## Wrong if

A production fail site still passes a bare family `E-NN`. Two different
checks share a number. A retired number is reused. The QR payload carries
anything that is not `E-NN` or `E-NN.MM` (no secrets, MACs, serials).
Boot0 arming, the pin, or the hex-key lines in `emmc-write.sh` change.
`known-failing.txt` or `visual-diff-allow.txt` grow. The tree is committed
or pushed.

## Decisions

1. **Uniqueness is per check name, not per source line.** The same check
   shares one number. Wrappers (`pf_emmc_fail $1`, `pf_extract_nonzero_file`
   `$_nz_code`, `pf_die_e17` / `pf_die_e18`) are not extra codes.
2. **One table:** `image/installer/lib/err-subcodes.txt` (`code` TAB
   `check-name`). Comments in that file state: numbers are never reused;
   a retired code stays in the table marked `retired:`.
3. **E-20 numbers** follow the requested order: `.01` clock, `.02`
   preflight-cheap, `.03` full-verify, `.04` verify cap, `.05` boot0 mode,
   `.06` boot0.gz, `.07` identity, `.08` layout, then rw release, release
   files, boot0 pin, uboot size, firmware, size, geometry, env.
4. **Consent E-21/E-22** (backup check) are `.01` in those families.
   Write-path E-21/E-22/E-23 get later numbers. `chk.result` stays the
   family (`fail E-21`) so job IPC is unchanged; `pf_verify_die` maps to
   `E-21.01` / `E-22.01` on the screen and report.
5. **QR** encodes `PF_INSTALL_URL` plus `&title=E-NN.MM` when the code
   matches `^E-[0-9]{2}(\.[0-9]{2})?$`. Anything else encodes the URL
   only. Rebuild per error (do not cache a previous payload).
6. **Badge** shows the full subcode. Chip width grows so `E-20.07` fits.
   `k_err` lookup strips `.\d\d` so family copy still applies. Add E-20
   and E-23 family rows.
7. **`pf_fw_show_error`** takes the subcode as its first argument (E-32.NN).
   No `report.txt` on that path (unchanged); badge and QR still get the code.
8. **Unavailable** stays family `E-20` (not a fail call site).
9. **Docs:** user-facing troubleshooting table in `docs/FIRST-BOOT.md`.
   `docs/EMMC-INSTALL.md` points at it. Keep commit/PR/doc text generic.

## Out of scope

Boot0 arming, `pf_emmc_boot0*` env, signing, hex-key lines, `#87`, CISO
SOFTs. Commit, push, PR.

## Units

| ID | What | Files | Tests |
|---|---|---|---|
| U6a | Table + static uniqueness scan | `err-subcodes.txt`, `list.txt.in`, `test_err_subcodes.sh` | every production fail site is `E-NN.MM` in the table; codes unique; docs list every code |
| U6b | Call sites + report | installer `*.sh`, `pf-firmware-load.sh`, `check.sh` / `check-job.sh` family IPC | `error=E-20.04` on verify cap; existing `$` greps updated |
| U6c | Badge, QR, family copy | `screens.c/.h`, `screens_copy.c`, `main.c` | `--error E-20.07 --dump` has `CODE` and `title=E-20.07`; invalid code omits title; chip label on shot `27-error-E-20.07` |
| U6d | Docs + mutants | `FIRST-BOOT.md`, `EMMC-INSTALL.md`, `check_installer_mutations.sh` | new mutants caught; `n` increases; 0 survivors |

## Risks

- `emmc-write.sh` boot0 hex-key lines must stay byte-identical.
- Packed installer scripts and `src/installer` change `uInitrd` hashes.
- `chk.result` must stay family-only or checking-flow tests break.
- Chip overlap with the title if width grows without moving `x`.
