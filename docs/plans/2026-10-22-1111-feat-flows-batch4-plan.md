# Batch 4 flows

Spec of record: `docs/flows/FLOWS.md`. Stacked on `feat/flows-batch3` `8052285`.

Wrong outcome: hook code outside `PF_DEV_HOOK`, a change to tls, timepol, timeset, install manifest/scripts, `backend/wpa_ctrl.c`, `synology.c`, or `source_live.c`, `known-failing.txt` growing, a skipped timeset test counted as a pass, a symlink or loose run directory accepted, the known-failing check exiting 0 when git cannot prove the list, household data in the repo, the host runner leaving the fbdev dev-hook path, a device touched, or `make test` not green.

## Decisions

- Dev seeds, `docs/HOOKS.md`, `docs/plans/*`, `platform/dev_hook.c`, and the flow runner store `photos.example.invalid` and `cabin.example.invalid`. The share parser accepts only `*.quickconnect.to`. A same-length rewrite (the existing `rewrite_example_host`) runs before a URL is typed, submitted, or written into `secrets/synology.conf`. The secret text is `smithphotos.example.invalid` so the QuickConnect id matches the row id. The sources.txt host column stays the example host. `src/layout.json`, `ui/layout_gen.c`, `docs/NETWORK.md`, Dockerfiles, parser fixtures, and `synology.c` stay as they are.
- `seed photo` prescales `out/test-photos/wide.jpg` into the resolved photo directory (real directory, euid, not a symlink) as stem `one` with an empty caption date. F01 issues it before the show opens, so steps 11–12 catalog that photo and land on plain 20. A missing photo directory is `err`.
- `fault wifi connect ok|wrong|unreachable [MS]` takes an optional delay, 0..30000, default 400. Out of range or an extra token is `err` and does not change the armed mode. While the fake result is not ready, connect reports busy so screen 04 stays up. F14 step 4a arms `ok 5000` and starts a join before tapping Cancel. `fault clear` restores 400.
- `be_wifi_fake_reset()` clears `g_fake_up`, `g_fake_have`, the pending status, the ready time, and both SSID buffers. `fault_clear` calls it. The real body is in `wifi_wpa.c` under `PF_DEV_HOOK`. `backend_fake.c` has an empty stub so the unit test and the sim still link. The behavior check runs in the flow binary.
- `zone_token_ok` rejects a leading `/`. `Europe/Berlin` still displays. The asan zone case covers `/Europe/Berlin`.
- `test_timeset_harden` probes unprivileged user namespaces once in a child. If that fails, it prints `SKIP test_timeset_harden: unprivileged user namespaces unavailable (...)` and returns before any CHECK. A skip counter makes the unit summary `N tests, 0 failures, K skipped` when K > 0. The timeset binary is unchanged.
- `tests/check_known_failing.sh` exits nonzero when git is unavailable, `origin/main` is missing, or merge-base fails. Growth always fails. The commit-message phrase is gone. `.github/CODEOWNERS` gives `known-failing.txt`, the script, and CODEOWNERS to `@PixnBits`. `--self-test` covers a PATH without git, a non-repo directory, a repo without `origin/main`, growth even with the old phrase, and a shrink.
- Unset `PF_RUN_DIR` prefers `$XDG_RUNTIME_DIR` when it is set. That parent must already be a real directory, owned by the euid, mode 0700, and not a symlink. A bad parent is refused and is not replaced with `/tmp`. `mkdtemp` creates `pf1007-run-XXXXXX` under that parent, or under `/tmp` when `XDG_RUNTIME_DIR` is unset. The new directory is `lstat`'d and must be a real 0700 directory owned by the euid. The socket `bind` already uses `umask(077)` and restores it; the test checks mode 0600 or tighter and that the umask is restored. `pf_config_write` already writes `secret=1` files mode 0600 via temp, fsync, rename, and directory fsync. A test with umask 0 locks that. Non-secret files stay 0644. No new secret format.

## Tests

- `rm -rf out` then `set -o pipefail; TMPDIR=$(mktemp -d) make test` exits 0, run alone. This host skips `test_timeset_harden`.
- `known-failing.txt` stays F02 only.
- Hook code stays under `PF_DEV_HOOK`. `tests/check_frame_hook.sh` runs as part of `make test`.

## Out

- tls, timepol, timeset sources, install manifest/scripts, `backend/wpa_ctrl.c`, `synology.c`, `source_live.c`.
- Device tools. Push. Rebase, amend, history rewrite.
- Flipping non-secret config files to 0600.
- `src/layout.json` and generated `ui/layout_gen.c`.
