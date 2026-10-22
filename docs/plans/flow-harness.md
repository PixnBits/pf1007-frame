# Host flow harness

## Goal

`make test` reads `docs/flows/FLOWS.md` (F01–F28), drives the UI through the device input path, and prints `flows: N pass, M pending, K known-failing, U unexpected-pass, F fail` with `N+M+K+U+F=28`. The run exits non-zero when `F>0` or a list check fails. A cell that contains `TBD-spec` is not asserted and is not invented. Pending is not a failure. A flow on `tests/flows/known-failing.txt` that fails is `known-failing`. A listed flow that passes prints the banner `!!! KNOWN-FAILING FLOW NOW PASSES: Fnn -- remove it from tests/flows/known-failing.txt !!!` on stderr and in the summary, and does not fail the run.

The change is wrong if the sweep deletes a `/tmp/pf1007-*` path this process did not create, if a TBD-spec cell is filled in, if `platform/dev_hook.c` or `-DPF_DEV_HOOK` is part of `make frame`, if two clean `make frame` builds of `out/frame/pf1007-ui` and `out/frame/lib/pf1007/pf1007-timeset` differ because of this work, or if a forbidden file changes behaviour.

## Reuse, do not copy

U1 flush rows and the U2 wpa boundary predicate stay in `docs/plans/efficiency-u1u2.md`. This plan does not restate the frozen rects or the predicate bullets. The flow fake rejects a quoted `psk` and accepts 64-hex because that predicate already says the device supplicant does. `wpa-gen` block rules stay in `docs/HOOKS.md` (v=1, `ssid_hex`, `key_mgmt`, `psk`, skip reasons). The fake applies those rules. It does not duplicate them here.

Do not create `pf1007-frame-host`. The host runner is `out/bin/pf1007-flow`. Do not link `backend/backend_fake.c` with `backend/wifi_wpa.c`.

## Files

| Unit | Files | Role |
|---|---|---|
| U1 sweep | `tests/tmp_sweep.c`, `tests/tmp_sweep.h`, `tests/test_main.c`, `Makefile` link wraps | Do this before any `make test`. |
| U2 hook | `platform/dev_hook.c`, `platform/dev_hook.h`, `platform/dev_input.c`, `platform/dev_input.h`, `platform/sim_sdl.c` (pump under `PF_DEV_HOOK`), `tests/test_dev_hook.c`, `tests/check_dev_hook.sh`, `docs/HOOKS.md` | Dev builds only. |
| U3 fake wpa | `tests/fake_wpa.c`, `tests/fake_wpa.h`, `tests/test_fake_wpa.c` | Control-socket fake. `tests/test_wpa.c` stays as it is. |
| U4 synology and clock | no new product files | `tests/mock_net.c` and `pf_source_live_test_point` (already in `backend/source_live.c`). `pf_clock_test_hooks` in `src/net/clock.c`. |
| U5 runner | `tests/flow_parse.c`, `tests/flow_parse.h`, `tests/flow_run.c`, `tests/flow_main.c`, `tests/test_flow_parse.c`, `tests/flows/known-failing.txt`, `tests/check_known_failing.sh`, `docs/flows/README.md`, `Makefile` | `out/bin/pf1007-flow` runs inside `make test`. |
| U6 doc | `docs/HOOKS.md` section "Dev input hook" | Build, socket, commands, replies. `make dev` writes `out/bin/pf1007-flow`. |

Not modified: `src/net/tls.[ch]`, `src/net/timepol.*`, `src/net/timeset_main.c`, `tools/frame/install.manifest`, `tools/frame/install-timeset.sh`, `backend/wpa_ctrl.c`, `backend/source_live.c`, `src/sources/synology.c`, `config/`, secrets handling, and every `FRAME_SRCS` file. The hook must not change the frame hash.

## U1 — sweep

`tests/tmp_sweep.c` today snapshots every `/tmp/pf1007-*` name and, at exit, deletes names that were not in the snapshot. A directory another process created during the run is deleted.

Replace that with a registry. Linker `--wrap` on `mkdtemp`, `mkstemp`, `mkostemp`, `mkstemps`, `mkostemps`, `fopen`, `mkdir`, and `creat` records a path only when this process creates it and the basename starts with `pf1007-`. `open` / `open64` stay unwrapped: ASan interposes them, and existing tests that `open` a `/tmp/pf1007-*` file already unlink it. The exit sweep `nftw`s only registry paths (`FTW_DEPTH|FTW_PHYS`). It does not scan `/tmp`. Overflow refuses to delete anything. The sweep runs only in the process that registered `atexit` (`getpid` check), so a forked child that `_exit`s or `exec`s does not delete the parent’s directories.

`pf_tmp_sweep_mark` / `pf_tmp_sweep_since` delete only paths noted after the mark, so a test can run while `main` already holds `/tmp/pf1007-test-*`. `pf_tmp_root()` is `TMPDIR` when that value is an absolute directory, otherwise `/tmp`.

Test, in `tests/test_main.c` before the suite’s own `mkdtemp`: this process `mkdtemp`s a `pf1007-*` directory; another process (`/bin/mkdir` via `posix_spawn`) creates `/tmp/pf1007-foreign-<pid>`; `pf_tmp_sweep_since` removes only the owned directory; the foreign directory is still there; the test then `rmdir`s it so the leftover scan stays clean.

`make test` leftover scan keeps `/tmp` and also scans `${TMPDIR}` when that directory is not `/tmp`.

Wrap flags go on every link that includes `tests/tmp_sweep.c`: `pf1007-test`, `pf1007-asan`, `pf1007-screens`, and `pf1007-flow`.

## U2 — dev input hook

Unix `SOCK_STREAM` at `$PF_RUN_DIR/dev-hook.sock`, mode 0600. One line in, one line out. Commands:

- `tap x y` — logical pixels
- `text <utf8>` — rest of the line
- `key POWER short|long`
- `query` — `{"screen":"<id>","key":"up|short|long|down"}`

`platform/dev_hook.c` `#error`s unless `-DPF_DEV_HOOK` is set. The string `pf1007-dev-hook` and the symbol `pf_dev_hook_start` live only in that file. The marker is `__attribute__((used))` and `pf_dev_hook_start` takes its address: a first-byte compare is constant-folded at `-O2` and `strings(1)` then misses it. `Makefile` adds the define and `platform/dev_hook.c` to the sim objects and to `pf1007-flow`. `FRAME_SRCS` and frame `CFLAGS` do not. `platform/sim_sdl.c` pumps the socket only under `#ifdef PF_DEV_HOOK`. Sim does not open `/run/pf1007`; it uses `PF_RUN_DIR` or `out/sim-run`.

The flow runner calls `pf_dev_hook_exec` in-process (same parser as the socket). One test in `pf1007-test` speaks the socket.

Shipped-build proof, `tests/check_dev_hook.sh`, run from `make test` and at the end of `make frame`:

- `make print-frame-srcs` must not list `platform/dev_hook.c` or `platform/dev_input.c`.
- When `out/frame/pf1007-ui` exists, `nm -a` must not contain `pf_dev_hook` and `strings` must not contain `pf1007-dev-hook`.
- When `out/bin/pf1007-flow` exists, `nm -a` must contain `pf_dev_hook` and `strings` must contain `pf1007-dev-hook`. `make test` passes `--require-dev`, so a missing dev binary fails.
- A missing frame binary does not fail `make test`. A present symbol or string in the frame binary does.

`platform/dev_input.c` resolves a layout id to the element center (`pf_layout_get` + `pf_str`) and types by tapping `key.*`. The flow binary’s pixel tap writes `struct input_event` on a `SOCK_SEQPACKET` socketpair into `pf_touch_svc_fd` (the asan test’s path). Logical to raw matches `logical_to_raw` in `tests/test_touch_asan.c`: landscape `py = lx`, `px = 799 - ly`, then `tx = px * 640 / 800`, `ty = py * 960 / 1280`. Display is 800×1280, `LV_DISPLAY_ROTATION_270`. Sim’s pixel tap is an LVGL pointer on the 1280×800 window. Power uses `pf_power_event` / `pf_power_tick` and `pf_app_power`. No `/dev` node. `touch_svc.c`, `input.c`, and `fbdev_main.c` are not edited.

## U3 — fake wpa

`tests/fake_wpa.c` binds `PF_WPA_CTRL` as a unix datagram and speaks the same request/reply shape as the static mock in `tests/test_wpa.c` (`ATTACH`, `SCAN`, `SCAN_RESULTS`, `ADD_NETWORK`, `SET_NETWORK`, `SELECT_NETWORK`, `STATUS`, `REMOVE_NETWORK`, `ENABLE_NETWORK`, `GET_CAPABILITY`, `SAVE_CONFIG` → `FAIL`). It does not edit that mock or `backend/wpa_ctrl.c`.

- A `SET_NETWORK <id> psk` whose value is quoted replies `FAIL` and logs the line `Line 0: ASCII passphrase not supported`. A 64-hex `psk` replies `OK`. A quoted `sae_password` is not that rejection.
- Network ids increment. `STATUS` stays `COMPLETED` for the selected SSID for the life of the fake, including across UI screen changes (F03).
- Scan list, strongest first: `Smith Home`, `Smith Home 5G`, `Nguyen-WPA3` (SAE only, so the client marks it unsupported), `NETGEAR-42`, an open ESS, and three more secured nets (8 names, two pages of 4).
- Modes the runner sets: join ok, `WRONG_KEY`, no DHCP (do not create the resolv file), radio fail (empty results).
- On a new mtime of the `wpa-reapply` path, read `wifi.conf` with the `docs/HOOKS.md` v=1 rules and keep only blocks that pass. Log `wpa-gen skip block <n> <reason>` with reason `psk`, `ssid_hex`, `key_mgmt`, `extra`, or `duplicate`.

The runner creates `PF_RUN_DIR` (mode 0750) before `be_init`, points `PF_WPA_CTRL` and `PF_RESOLV_CONF` inside it, and writes the resolv file only after the fake has emitted `CTRL-EVENT-CONNECTED` and the client has snapped the absent file. That is the existing `resolv_changed` join path. No DHCP means the 20 s phase ends in `BE_UNREACHABLE` without a harness edit of `wpa_ctrl.c`.

`pf_sntp_gate` in `backend/network.c` already returns 1 and does not step the clock. This plan does not change it. F23 step 9 (`fake: no NTP` → `04x`) therefore asserts the spec against that behaviour.

Unit checks in `pf1007-test`: quoted `psk` is `FAIL` plus the log line; 64-hex is `OK`; a second `STATUS` is still `COMPLETED`; a bad block is skipped and a later good block is loaded after reapply.

## U4 — fake Synology and clock

Reuse `pf_mock` (127.0.0.1 only, already how `tests/mock_net.c` works). Do not change its certificate CN. The runner sets `pf_source_live_test_point` the way `share_link_e2e` in `tests/test_touch_asan.c` does: `qc_host` `qc.test.local`, `relay_host` `relay.test.local`, ports from the mock, resolv `nameserver 127.0.0.1:<dns>`. The seeded secret is rewritten from `smithphotos.example.invalid` to `smithphotos.quickconnect.to` so the QuickConnect id matches the row. An unquoted submit still rewrites `photos.example.invalid` to `photos.quickconnect.to`. The suffixes are the same length, and the URL still reaches the mock. `source_live.c` and `synology.c` are not edited.

Outcomes: `login_code` 0 ok, 1001 wrong password, mock stopped or a closed port for unreachable, `pf_mock_use_cert` 2 or the extra self-signed field for the bad cert. Which outcome follows the step’s `fake:` cell.

Clock: `pf_clock_test_hooks`, wall time starts at 0 (1970-01-01). `set` returns -1 while the gate is closed (F08, and any `fake: no NTP answer`). The UI monotonic clock and `lv_tick` advance together on `wait` so a 2 minute step does not sleep wall time. When a step says NTP answers, `set` succeeds and the wall clock moves to `PF_SOURCE_DATE_EPOCH` or later so `pf_clock_ready` is true. F08 step 2 is not TBD-spec. The product maps `BE_LINK_CLOCK` to `06tm-clock-closed` (`backend/source_flow.c`). This plan does not change that file. The runner asserts the spec sentence (stay on `06c`, do not fail). A mismatch is a flow failure.

## U5 — parse and run

`tests/flow_parse.c` reads `docs/flows/FLOWS.md`:

- A heading `## Fnn` starts a flow. `[v6.9]` on the heading marks the flow.
- The table is `step | screen_id | input | expected`. A row whose step cell contains `(alt from N)` or `(variant)` is a branch.
- `end_state:` through the closing fence is line-oriented (`final_screen`, `wifi`, `files_saved`, `toasts_errors`).

TBD count, so the parser and the doc agree: 33 lines contain `TBD`. Three of those are header conventions (not cells). One body cell (F14 step 4 expected) contains `TBD-spec` twice. A cell or end_state line whose text contains `TBD-spec` is one non-asserting cell. The header lines are not cells.

Screen tokens, longest first, against `ui/screen_names.c`: match the whole id or `token` + `-`. `02` matches `02-wifi-list` and does not match `02e-wifi-none`. `20` matches `20-slideshow` and does not match `20t-tap-controls`. `A → B` and `then` settle on the last token. `or` and `/` accept any listed token. No token in `expected` means stay on the screen column. The screen column is the screen before the action when it is a single token. A semicolon tail is dropped when it starts with a backtick, contains `if not`, or contains neither `→` nor `then`. A tail that contains `→` or `then` stays (`band hides after 8 s → 20p`, `then 01`). `reboot → 01; setup later reaches 05e` lands on `01`.

Pending: a flow fails when an asserting check fails. Otherwise it is pending if any cell or end_state line contains `TBD-spec`, or a step or the title is `[v6.9]`, or the screen token is `30p2` / `37` / `38` (and their legend suffixes) which this tree does not render. Otherwise it passes. F18 and F19 are pending from the title and are not driven. Skipped v6.9 steps are not executed. The parent reclassifies a listed failure as `known-failing` and a listed pass as `unexpected-pass`. `N + M + K + U + F = 28`.

`tests/flows/known-failing.txt` is `Fnn` plus one honest reason. The parser rejects a malformed line, an unknown id, and a duplicate. `tests/check_known_failing.sh` compares that file to the copy at `git merge-base HEAD origin/main` (missing there means empty). Growth fails. Shrink or equal passes. A larger list is approved by CODEOWNERS review (`.github/CODEOWNERS` names `@PixnBits` for the list, the script, and CODEOWNERS), not by a commit message. Missing git, a missing `origin/main`, or a failed merge-base exits nonzero. No environment bypass. `make test` runs `--self-test` first. An uncommitted new entry fails the real check. The rule is written in `docs/flows/README.md`.

`files_saved`: a line containing `TBD-spec` is skipped. `none` means no new `secrets/wifi.conf` and no new `secrets/synology.conf`. A named file is asserted only when the line names one and has no TBD-spec. `wifi: unchanged` compares `be_wifi_status` to the snapshot taken after prepare. Quoted copy is checked only when `pf_app_test_text` returns text that contradicts a quote; wording the API cannot see does not fail.

Branches re-exec `pf1007-flow --flow Fnn --branch k` so LVGL starts clean. Branch 0 is the main steps. `(alt from N)` replays steps `1..N` and then that alt step. `(alt)` with no `from` is that step alone. An alt whose landing is not in `final_screen` keeps that landing (F12 cancel stays on `20`; `final_screen: 01` is the reset). A simulated reboot reloads `wifi.conf`; a missing file drops the link.

`make test` builds `out/bin/pf1007-flow` from the screenshot objects except `platform/headless.c`, `tests/test_present.c`, and `backend/backend_fake.c`, plus `wifi_wpa`, `wpa_ctrl`, `network`, `source_live`, `NET_SRCS`, `mock_net`, `fake_wpa`, `touch_svc`, `dev_hook`, `dev_input`, and the flow sources. Extra objects use `CFLAGS_LV` plus the epoch and the testsrv mbedtls include. `-DPF_DEV_HOOK` is on the hook and the sim/flow compiles only.

## Absence proof

`tests/check_dev_hook.sh` as in U2. Two `rm -rf out && make frame` runs must print the same sha256 for `out/frame/pf1007-ui` and `out/frame/lib/pf1007/pf1007-timeset`. Nothing in `FRAME_SRCS` is edited, so the hook cannot move those hashes.

## Verify

`set -o pipefail; TMPDIR=$(mktemp -d /tmp/flowb-XXXX) make test` as the normal user, not in a user namespace. Before that run, wait if another `pf1007` `make test` is already running. Then plant one failure in each new category, show the non-zero result, and revert: a flow step check on a flow that is not listed, the quoted-psk expectation, hook absence in the frame binary (or the source list), the foreign-directory survival check, the known-failing loud report, and the growth check. Plants do not stay in the tree. The growth check's own unit test is the proof while the working-tree list is still uncommitted.

Last host run (`TMPDIR=/tmp/flowb-OhSh`): unit `5825 tests, 0 failures`, screens `match 65`, asan touch ok, hook checks ok, then `flows: 2 pass, 18 pending, 8 known-failing, 0 unexpected-pass, 0 fail`. `make` exited 1 at the real growth check (shell exit 2 with `pipefail`) because the eight entries are still uncommitted. That run predates the fail-closed rule. A commit message does not approve growth; `.github/CODEOWNERS` does.

## Risks accepted

`tests/flows/known-failing.txt` lists the spec sentences this tree does not implement: F02 leaves the scanning screen after the first passive scan, F07 retry opens `06a`, F08 clock-closed opens `06tm`, F22 does not draw the two-finger panel over an unchanged photo, F23 has no network-name keyboard, F24 self-signed opens `06f`, F25 never selects `05b`, and F27 never selects `20d`. F10, F11, F12, F14, and F28 are not on that list. No product file is edited to turn a listed flow green. An uncommitted list grows against `origin/main`, so `tests/check_known_failing.sh` fails. A larger list is approved by CODEOWNERS review, not by a commit message.
