# CISO r1: one lock path, kernel holder, main-path test

## Goal

One UI draws on the framebuffer. A second process is refused with exit 6 before it opens fb or input, even when `PF_RUN_DIR` differs. The supervisor kills only a kernel flock holder that is the UI binary and the UI uid. Heartbeat age uses the same clock as `/proc/uptime`.

## Wrong if

- The lock path still follows `PF_RUN_DIR` or `pf_ready_dir()`.
- A shipping or frame-dev binary contains `pf_single_test_` or `pf_fbdev_test_`.
- The supervisor kills a pid read from the lock file the UI user wrote.
- `mono_ms` is compared to `/proc/uptime`, or a missing heartbeat is stale before 120 s from child start.
- The main-path test can pass when `pf_single_acquire` is removed from `main`.

## Decisions

- Lock file is the literal `/run/pf1007/ui.lock`. It ignores `PF_RUN_DIR`. Tests override the path only under `PF_TEST` via `pf_single_test_set_lock_path`.
- Do not flock `/dev/fb0`. That lock is advisory, starts only after open, and `map_fb` closes the fd after mmap. The fixed path is taken before any device open, including a process that never reaches `/dev/fb0`.
- Missing `/run/pf1007` is fail-closed: exit 6, `pf1007: ui lock refused`. Do not mkdir.
- Holder identity is the `FLOCK` `WRITE` line in `/proc/locks` whose `major:minor:inode` matches `stat` of the lock file (glibc `dev_t` decode, not the kernel-internal 20-bit split). Exe must be exactly `/usr/bin/pf1007-ui` or that path plus ` (deleted)`. Real uid must equal `UID_` (1007), not the username. Prefer the supervisor's child, its descendant, or its process group when that also matches. Re-check exe and uid immediately before `kill -9`. Keep killing.
- No `/proc` root override in the device script. The host test extracts the helpers and substitutes paths on the copy.
- Heartbeat file keeps `beat=` and `mono_ms=` and adds `boot_ms=` (`CLOCK_BOOTTIME`). The shell compares `boot_ms` to `/proc/uptime`. A missing or unusable heartbeat is not stale until 120 s after `ui_born`. A present heartbeat is stale when the whole-second gap is greater than 30. The in-process watchdog stays on `CLOCK_MONOTONIC`.

## Tests

- `single_runDir_conflict`: two processes, different `PF_RUN_DIR`, one shared `PF_TEST` lock path, second exit 6.
- `single_main_blocked`: real `pf_fbdev_main` with the lock held, exit 6, fb and input spies stay 0. Removing `pf_single_acquire` fails this test.
- `tools/frame/tests/ui-lock/run.sh`: fake `/proc` plus one real flock tag check.
- `make test` with a private `TMPDIR`, then `make frame-hook-check`.
