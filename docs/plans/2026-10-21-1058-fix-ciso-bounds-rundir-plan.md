# CISO review: live bounds checks and dev-hook run dir

## Decisions

- Codepoint runs longer than `CP_N` (512) truncate on a codepoint boundary. In-bounds runs, including a run of exactly `CP_N`, measure and draw as they do today.
- `stash()` writes nothing and returns an error when the 64KB arena or the 192-slot job table cannot take the string. Callers do not publish a job or a layer for that failure.
- `-DNDEBUG` leaves `REPRO_CFLAGS`. Reproducible frame builds keep prefix maps, `-frandom-seed=pf1007`, and `--build-id=none`.
- Frame-dev with `PF_RUN_DIR` unset creates a private `mkdtemp` directory (mode 0700) and sets `PF_RUN_DIR` to it. An explicit directory must already exist, be owned by the euid, be mode 0700, and not be a symlink (`lstat`). It is not created. `umask(077)` wraps the socket `bind`. Startup prints the socket path on stderr.
- The flow harness keeps calling `pf_dev_hook_start` on its mode-0750 run directory. The ownership and mode checks live on the prepare path, not inside `start`.
- A `PF_DEV_SEED` file is opened with `O_NOFOLLOW`. `fstat` of that fd refuses a non-regular file, a file not owned by the euid, or a group- or world-writable file. The bytes are not applied.
- The simulator's unset default stays `out/sim-run`. An explicit `PF_RUN_DIR` there uses the same directory check.

## Units

### U1. Type bounds

Files: `ui/type.c`, `ui/type.h`, `tests/test_touch_asan.c`.

Tests: exactly `CP_N` codepoints is wider than `CP_N-1` and equal to a longer run; one string that fills `ARENA_N` then one more byte leaves the arena and job count unchanged; `JOB_N` jobs then one more leaves both unchanged; a string longer than the arena from an empty table writes nothing. The ASAN binary runs this. `pf_type_self_test` runs it too, so `make test`'s screenshot binary covers the same logic.

### U2. Drop `-DNDEBUG`

File: `Makefile` (`REPRO_CFLAGS` only).

### U3. Dev run directory and seed file

Files: `platform/dev_hook.c`, `platform/dev_hook.h`, `platform/dev_hook_ui.c`, `platform/dev_hook_ui.h`, `platform/sim_sdl.c`, `tests/test_dev_hook.c`.

Tests: unset `PF_RUN_DIR` yields two different private directories, not `/tmp/pf1007-run`, mode 0700, owned by euid; a missing path, a mode other than 0700, a symlink, and a non-directory are refused and not created; a 0700 directory is accepted; a group-writable, world-writable, or symlink seed is not applied; a mode-0600 regular file owned by the euid still applies; the bound socket is mode 0600.

### U4. Frame string check and docs

Files: `tests/check_frame_hook.sh`, `docs/HOOKS.md`, `README.md` (the frame-dev run-dir sentence only).

The non-dev frame binary grep also rejects `pf_dev_` and `PF_DEV_SEED`. Docs describe the private directory, the startup socket line, and the seed-file refusal.

## Out of scope

Commits, pushes, rebases, `<pf1007-workspace>`, `adb`, `fastboot`, `sunxi-fel`. Flow run directories stay mode 0750. Sim's unset default stays `out/sim-run`.

## Done when

`make test` with a unique `TMPDIR` reports 9 flows passing, F02 known-failing, and 0 fail.

Lesson: `~/.grok/lessons/pf1007-frame-flows-b1/ndebug-type-bounds.md`. The private-dir prefix `"/tmp/pf1007-run-"` is 16 bytes.
