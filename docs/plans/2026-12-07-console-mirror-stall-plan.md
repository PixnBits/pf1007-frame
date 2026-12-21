# Console mirror stall and E-20 preflight (frame log)

## Goal

The first real-frame eMMC install failed E-20 in preflight (`verify cap`).
Confirm or refute the ttyGS0 close-stall hypothesis from the evidence,
then fix the five listed failures. Leave the worktree uncommitted.

## Wrong if

A gate, pin, record, or proof is weakened. The boot0 pin changes. Pre-write
failures use `PF_EMMC_PARTLY`. The verify cap includes logging or cheap
preflight. `pf_trace` blocks on a mirror close. Identity is pointed at the
p3 `ext_csd.bin` copy. The tree is committed or pushed.

## Hypothesis (from evidence, before the fix)

**Partly right.**

Confirmed: after up=4.45 on boot 2, `pf_trace` lines are ~16 s apart (ro
flags, mounts `elapsed=16.08`). That matches u_serial `GS_CLOSE_TIMEOUT`
(15 s) plus overhead. `pf_trace_mirror` spawns `--nbwrite /dev/ttyGS0` per
line; open/write are `O_NONBLOCK`, `close()` waits to drain when the host
is not reading. Boot 1 spacing is ~0.4 s.

Refuted as the cause of this 745 s E-20: between `progress install 1
preflight` at up=1582.05 and `blocks` at 2327.85 there are **zero**
`pf_trace` lines. 745/16≈46 lines would have appeared (stamp+spool happen
before mirror). 745 s matches `pf_install_full_verify` of 15634268160
bytes. Boot 1 pass1 of the same size was 710 s; consent checking on boot 2
was ~703 s. `PF_CHECK_RAW_BPS=22500000` ⇒ ~695 s. The 600 s cap requires
26.1 MB/s, faster than the measured and documented rates. The device fails
the cap with no logging stalls.

`emmc_name=unknown` because `PF_EMMC_MANUF` is never assigned. Report
prints `${PF_EMMC_MANUF:-unknown}`. Sysfs `device/name` exists; identify
does not copy it.

## Decisions

1. **Mirror must not block `pf_trace`.** Production `--nbwrite` of
   `/dev/ttyGS0` skips the write unless `TIOCM_DTR` is set (host has the
   gadget open). `tcflush` before close. Shell `pf_trace_mirror_one`
   bounds the child (~0.25 s) and does not wait out a stuck `close()`.
   Test-only `PF_TRACE_MIRROR_HOOK` injects a stalling close. `/dev/kmsg`
   uses the same bound. Do not background without a bound (zombies). Do
   not use GNU `timeout` vs busybox `timeout -t` as the bound.

2. **Verify cap times only `pf_install_full_verify`.** Unset
   `PF_EMMC_VERIFY_CAP_S` uses `max(600, 1.5 * raw_bytes / 22500000)`.
   Explicit `0` still fails. `FAIL why=` is logged and written to
   `report.txt`.

3. **Pre-write E-20 uses `eMMC unchanged`.** Marker-aware: any
   `install.step{3..8}.started` or `.done` keeps `PF_EMMC_PARTLY` (resume
   after a user-area write). E-21/22/23 after a write stay PARTLY. Error
   screen paints `what` when it contains `eMMC unchanged` as well as
   `partly changed`.

4. **`Installing…` is a separate progress view**, not a sixth backup row.
   `--progress install` is accepted. `pf_emmc_progress` paints it.

5. **`PF_EMMC_MANUF` from sysfs `device/name` during identify.** Report
   falls back to that file when the variable is empty. Do not add
   identity lines to production `MANIFEST.txt` (would break
   `test_manifest_raw`). Do not hash p3 `ext_csd.bin` for identity.

## Out of scope

Boot0 arming, `pf_emmc_boot0*` env, signing, #87, CISO SOFTs from #106.
`image/initramfs/init`, `mkrd-blind.sh`, `known-failing.txt`,
`visual-diff-allow.txt`. Commit, push, PR.

## Units

| ID | What | Files | Tests |
|---|---|---|---|
| U1 | Non-blocking mirror | `src/installer/main.c`, `image/installer/lib/trace.sh` | `test_trace.sh` stall hook < 2 s |
| U2 | Verify-cap isolation + why | `emmc-write.sh`, `common.sh`, `report.sh` | cap 0 still fails; cheap sleep 2 s + `CAP_S=1` passes; `why=verify cap` in log and report |
| U3 | Unchanged vs PARTLY | `emmc-write.sh`, `screens.c`, docs | pre-write E-20 greps `eMMC unchanged`; layout-with-step3 and E-21 stay PARTLY |
| U4 | Installing screen | `screens_copy.c/.h`, `screens.c/.h`, `main.c`, `common.sh`, `emmc-write.sh`, `test_installer_screens.c` | `--progress install` rc 0; apply path calls it; one new shot |
| U5 | `emmc_name` | `identify.sh`, `report.sh` | `pf_emmc_manuf_read` = `goodman`; report `emmc_name=goodman` |

## Risks

- `emmc-write.sh` boot0 hex-key lines must stay byte-identical.
- Nested mutation anchors: each mutant is a fresh copy.
- Packed `image/installer` and `src/installer` ⇒ `make image-sd` at both umasks.
- Signals only own descendants (`tests/lib/own_group.sh`). Never `kill -1`.
