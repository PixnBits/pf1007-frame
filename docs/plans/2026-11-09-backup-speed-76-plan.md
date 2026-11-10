# Backup speed (#76)

Fail closed. Do not gunzip the whole user image, do not drop pass1 == pass2 == zcat, do not invent a hash, and do not write a scratch file larger than the extract prefix. The eMMC stays read-only.

1. **Prefix extract.** `pf_extract` decompresses only `min(raw_bytes, PF_EXTRACT_PREFIX_BYTES)` (default 1342177280, 1280 MiB; stock system p7 ends at byte 1195376640). `gzip -dc | head -c N` ignores gzip's SIGPIPE. The work file must be exactly N bytes or the step is E-08 "short read of the backup". `truncate -s` then makes the logical size `raw_bytes` so fwtool still sees the full image. `raw_bytes` comes from MANIFEST.txt when `pf_manifest_bytes_ok` accepts it, else `PF_EMMC_BYTES`, else E-08. `pf_space_check` runs first for N + 64 MiB (E-03). A system partition past the prefix keeps E-08 and names the prefix size. `PF_EXTRACT_MODE=real` is unchanged.

2. **Step 1 is Getting ready.** Progress key `ready`, painted with `pf_progress ready` before identify and layout. `pf_space_before` and `PF_STEP=space` stay. The manifest-without-backup.done path still paints verify and still skips pass1 and pass2.

3. **Time hints.** ready about 1 min, pass1 about 12 min, pass2 about 24 min, verify about 12 min, extract about 3 min. The keep line says about 55 minutes. Measured on the frame (timed USB run on this branch): ready 28 s, pass1 11 min 54 s, pass2 23 min 45 s, verify 11 min 44 s, manifest 36 s, extract 2 min 52 s, total 51 min 41 s. Earlier r13 run: pass1 19.8 min, pass2 about 28 min, verify about 20 min, extract 14.7 min.

4. **Recorded gzip hash.** Verify hashes the gzip on the way into `gzip -dc` by omitting streamstat `-o` (stdout). `-o -` is a file named `-` and is not used. `PF_GZ_SHA` / `PF_GZ_BYTES` are exported only when the stat sha is 64 lowercase hex and the byte count equals `wc -c`. The manifest uses those values only after the same check, and records `gz_hashed_mtime`. Otherwise it runs sha256sum. Later boots skip sha256sum of the gzip only when that mtime still matches, the size matches, `PF_FORCE_REHASH` is not 1, and `verify.fail` is absent. Silent bit-rot that keeps size and mtime is the residual risk.

5. **Smaller p3 inode table.** `pf_mke2fs_backup_argv` adds `-i 8388608`. BusyBox 1.37 accepts `-N` and ignores it. With `-b 4096` this ratio is 16 inodes per group (one inode block) from 4 GiB through 64 GiB. `-F`, the label, the magic check, and E-18 stay.

6. **Faster SHA-256, same digest.** Frame `streamstat` links the block function generated from Linux 6.12.113 `arch/arm/crypto/sha256-armv4.pl` (vendored, member sha recorded in `third_party/LOCK`). The portable C block function stays the reference and the host binary. NEON when `HWCAP_NEON` is set, else the integer ARMv7 function, else C. A failed in-process self-check falls back to C and does not produce a digest from the failed implementation. The digest is SHA-256, bit-identical to C, so existing backups and `MANIFEST.txt` lines stay valid. On-device known-answer test, from the installer dev console: `/usr/bin/streamstat --selftest` (`image/initramfs/list.txt.in` installs that path). Expected lines are `impl=c ok`, `impl=arm ok`, and `impl=neon ok`.

**CISO REVIEW REQUIRED: third-party assembly in an install-gating hash.** Pass 1, pass 2, and verify trust this assembly for the raw eMMC digest when the frame binary runs. The C reference, the in-process self-check, and `--selftest` are the checks around it. This is not reviewed until CISO signs off. The same note is in `third_party/sha256-armv4/README.md`. Generation constraints (perl basename, non-executable stack, xorshift zeros versus the non-zero count) are in `~/.grok/lessons/pf1007-frame/sha256-armv4.md`.

## Frame request: UI event log and pf-boot.log across boots

A frame test cannot tell why a tap did nothing, and a power cycle replaces `pf-boot.log`. Acted-versus-ignored behaviour stays as it is. Nothing new is written to the eMMC, `/dev`, or any path other than the RAM spool, PFREPORT, and p2 `/log`.

### U7. UI event lines

The installer UI logs one sanitized line per screen, confirm-lock change, tap, ignored tap, Yes hold, and decision. `t` is monotonic milliseconds since the UI process start. `boot` is seconds from `CLOCK_BOOTTIME` (or `/proc/uptime`). The line is `ui t=<ms> boot=<s> event=<name> key=value`. Characters outside `[A-Za-z0-9_=.:,/ -]` are dropped.

The line is appended and flushed to `PF_TRACE_SPOOL` when that variable is set, and written to stderr. It is also appended to `PF_UI_LOG_PERSIST` when that variable is set, with one `fsync(fd)` per line on that file only. The spool is fsynced on an ignored tap and on the decision. The shell passes `PF_TRACE_SPOOL` (default `/tmp/pf-boot.log`) into the UI process, and does not export it in the parent when it was unset. It sets `PF_UI_LOG_PERSIST` to `$PF_P4/pf-ui-events.log` only when `pf_card_dir_ok` accepts `$PF_P4`. Before each consent `pf_ui`, a file already at 256 KiB is rotated to `pf-ui-events.log.1` (one old copy). After a consent, progress, or error `pf_ui` returns, the shell calls `pf_trace_persist`.

The 500 ms arm and the confirm lock still decide the action. The host test injects a click before 500 ms, a click after, a locked Yes, and an accept. Ignored clicks log `event=click_ignored reason=arm_guard` or `reason=locked`.

### U8. pf-boot.log across boots

The first persist of a boot snapshots the existing card file as the base and writes one separator. Later persists in that boot rewrite base + that same separator + the current spool. The replace stays `cp` to `.tmp`, fsync, `mv`, fsync. The separator is `=== boot id=<boot_id or none> up=<uptime s> n=<counter> ===`. The counter is one plus the separator lines already in the base, capped at 9999. A RAM flag stops a second separator in the same boot.

`PF_BOOT_LOG_CAP` defaults to 262144. If base + separator + spool would exceed it, the file is rotated once per boot to `pf-boot.log.1` (the new `.1` replaces any older `.1`) and the base becomes empty. A spool that still does not fit keeps a head and a tail with a `... truncated N bytes ...` line so the result stays within the cap plus 1 KiB. p2 `$PF_LOG` uses the same function and its own base. `pf_trace_claim_success` matches `step=firstboot-complete result=ok` only after the last separator.

### Tests

`tests/installer/test_ui_event_log.sh` drives the host UI binary and checks the event lines, monotonic `t`, the character set, and that the log directory gains only the spool and the persist file. `tests/installer/test_boot_log_append.sh` checks append, the counter, atomic replace, one `.1`, truncation, claim scope, and a separate p2 base. Existing trace tests keep their security checks. Mutation anchors cover a missing arm-guard line, a missing locked-click line, overwrite, a missing separator, a stuck counter, no rotation, two old copies, no old copy, no cap check, a claim that sees older boots, and a UI log path under `/dev`.
