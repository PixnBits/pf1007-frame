# Single-instance UI lock

Goal: a second `pf1007-ui` exits before it opens `/dev/fb0`, an input node, or the dev-hook socket.

Wrong if: the host sim, screenshots, or asan take the lock; the pid text is treated as the lock; a dead holder's leftover file blocks; mainline init or a non-proposed device script changes; a real device is opened.

## Decisions

- Lock file is `$PF_RUN_DIR/ui.lock`, or `/run/pf1007/ui.lock`. Same directory as the ready and heartbeat files (`pf_ready_dir`). Tests inject it with `pf_ready_set_dir`. The UI does not create the directory.
- Open `O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW`, mode 0600, then `fstat`. Refuse a non-regular file or a file whose owner is not the euid. `flock(LOCK_EX|LOCK_NB)` is the authority. After it is held, truncate and write `pid=` for diagnostics. Keep the fd open.
- `EWOULDBLOCK` retries for 3000 ms (`CLOCK_MONOTONIC`, 50 ms sleeps), then one line `pf1007: another pf1007-ui is running` and exit 6 (`PF_EXIT_RUNNING`). Any other lock error is one line `pf1007: ui lock refused` and the same code.
- Call `pf_single_acquire` from `platform/fbdev_main.c` after `--list-screens` returns and before `pf_dev_hook_ui_prepare`. That prepare may set `PF_RUN_DIR`. Locking first makes an unset dev launch use `/run/pf1007/ui.lock`, the same file as the installed UI. `--list-screens` does not lock.
- The in-process watchdog `_exit(5)` on a stale main-loop stamp releases the flock before the supervisor wait returns. A wedged watchdog thread does not. `tools/frame/pf-standalone.proposed.sh` SIGKILLs a live `pf1007-ui` named by the lock file before each start, and while waiting if the process is at least 60 s old and the heartbeat is missing or more than 30 s behind `/proc/uptime`. Exe must be `pf1007-ui`. No `SIGSTOP`.

## Files

- `platform/single.c`, `platform/single.h` (new). Linked from the frame UI and the host test binary only.
- `platform/fbdev_main.c`, `platform/supervise.h`, `platform/supervise.c`
- `tests/test_single.c`, `tests/test_main.c`, `Makefile`, `tests/check_frame_hook.sh`
- `tools/frame/pf-standalone.proposed.sh`, `docs/HOOKS.md`, `tools/frame/WPA-GEN.md` (sha pin of the proposal)

## Tests

`single_second_refused`, `single_after_kill`, `single_hung_supervisor`, `single_stale_file`, `single_symlink`, `single_order`. Fixtures under `pf_tmp_root()` (honours `TMPDIR`), names not `pf1007-*`.

Lesson: `~/.grok/lessons/pf1007-ui-single/single-instance-lock.md` (lock before the dev hook rewrites `PF_RUN_DIR`; flock is per open-file description; the watchdog does not fire before the first pump; the supervisor must poll because `su` blocks).

## Out of scope

Sim, screenshots, asan, `third_party`, mainline init, `mkrd-blind.sh`, real devices, pushing.
