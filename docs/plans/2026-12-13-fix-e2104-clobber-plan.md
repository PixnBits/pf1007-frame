# E-21.04 trace-mirror `_path` clobber

Lesson: `~/.grok/lessons/pf1007-frame/e2104-clobber.md` (after the fix).

## Goal

Frame install #3 on `fcc70b0` refused `of=/dev/ttyGS0` (`kind=chr rdev=246:0`). Keep `pf_emmc_dd_user` handing the bound eMMC node to `pf-ofd-dd` after `pf_log` / `pf_trace` mirroring.

## Wrong if

- The writer's `S_ISREG` / `S_ISBLK`, `O_NOFOLLOW`, `O_EXCL`, or dev/ino/rdev pin is loosened.
- A test opens `/dev/mmcblk*`, `/dev/ttyGS0`, or any real block/char gadget node.
- `known-failing.txt` or `visual-diff-allow.txt` grows.
- boot0 pin, arming, UI, uboot env, fuses, init, `mkrd-blind.sh`, `boot.cmd`, kernel, or the rw-release knob change.

## Root cause (verified)

`pf_emmc_dd_user` copies `PF_EMMC_BIND_PATH` into `_path`, then `pf_emmc_ro_capture` / `pf_emmc_rw_release` call `pf_log` → `pf_trace` → `pf_trace_mirror` → `pf_trace_mirror_one`. That helper assigns `_path=$2`. POSIX sh has no `local`. The last production mirror is `/dev/ttyGS0`, so the later `pf_emmc_dd_once "$_path" ...` opens the gadget. The writer correctly refused the char device.

## Decisions

1. **Regression first.** `tests/installer/test_emmc_dd_clobber.sh`: real `pf_log` / `pf_trace` / `pf_trace_mirror_one` (no `pf_log` stub). A non-test-mode-shaped `pf_trace_mirror` calls the real `pf_trace_mirror_one` with fake kmsg + console paths under the temp dir (never `/dev/ttyGS0`). Stub writer records `of=`. Assert `of=` equals `PF_EMMC_BIND_PATH`. Second case: several tty mirrors, last ≠ bind path. RED on unmodified `fcc70b0`, GREEN at head.

2. **Call-time bind reads.** At the `pf_emmc_dd_once` site, pass `$PF_EMMC_BIND_PATH`, `$PF_EMMC_BIND_DEV`, `$PF_EMMC_BIND_INO`. `rdev=` inside `pf_emmc_dd_once` already reads `$PF_EMMC_BIND_RDEV` at argv build. Drop the stale `_path`/`_dev`/`_ino` copies in `pf_emmc_dd_user`. Do not make `pf_emmc_dd_once` ignore its arguments (fifo / path-gate tests pass a non-bind path).

3. **Rename + audit.** `trace.sh` hot-path helper names get a `_pftm_` prefix (`_path`, `_nb`, `_tm`, and the other short names on `pf_trace` / `pf_trace_mirror` / `pf_trace_mirror_one` / `pf_trace_stamp` / `pf_fsync_file` / persist). Fix every real clobber on the gate-to-dd path. List each (file:line, variable, who is clobbered).

4. **Mutation.** `emmc-dd-trace-clobber` restores stale `$_path` at the call site and `_path=$2` in `pf_trace_mirror_one`. Killed by the new test. Name count includes it.

## Out of scope

Changing `of=` to a different node. Kernel, init, `mkrd-blind.sh`, uboot, boot.cmd, boot0 pin, arming, rw-release knob, UI.
