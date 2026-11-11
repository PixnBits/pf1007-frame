# Dev-hook queue, hold2, fault, and seed

## Goal

The dev hook (`-DPF_DEV_HOOK`: frame-dev, sim, host flow) can type without sleeping on the main loop, hold two fingers, inject backend faults for the F07–F09 and F23–F25 and F27 states, and seed first-boot or source files.

The change is wrong if any of that is in `make frame`, if `src/sources/synology.c` or TLS or secret code changes, if `tests/flows/known-failing.txt` grows, if a test or check is weakened, or if a default (no fault set) path differs from today.

## Decisions

- `text` enqueues at most 256 bytes and replies `ok` immediately. A string that does not fit replies `err overflow` and enqueues nothing. One byte is injected per pump tick. The main loop does not sleep for a key. Upper case is shift, then the letter, on two ticks. A missing key taps `key.symbols`, then retries once.
- The socket pump does not inject the next key. The flow harness pixel path calls `turn`, and `turn` pumps the socket. Injecting inside the pump would recurse. The UI pump and `type_text` step the queue outside the pump. `type_text` drains before it returns, so the following `key.Next` still sees the typed text.
- Under `-DPF_DEV_HOOK` only, the frame and sim waits are capped at 80 ms, or 50 ms while text or `hold2` is outstanding. The shipped frame cap stays 1000 ms.
- `hold2 X1 Y1 X2 Y2 MS` replies `ok` and injects on later ticks. `err busy` if one is already active. Coordinates are logical and must sit in -10000..10000. `MS` is 0..300000. `MS` 0 releases on the next tick. The frame callback calls `pf_app_mt_frame`. The flow harness writes the existing touch socketpair and passes sim time. A fresh two-finger hold in the runner uses this command. "Two fingers down" and "lift one finger" stay on the old path. Raw centre stays 320,480 (logical 640,399).
- Faults live in `platform/dev_hook.c`. `source_live.c`, `wifi_wpa.c`, and `backend_fake.c` consult them only under `#ifdef PF_DEV_HOOK`. Those three files are compiled both with and without the define. The frame objects must not call the getters. `dev_hook.c` keeps its own copy of `pf_synology_state_name` tokens. It does not call that function: the simulator does not link `synology.c`.
- `fault syno` maps those names the way `map_sy` does. Aliases: `cert_invalid`, `self_signed` / `selfsigned`, `link_expired` / `link_invalid`, `no_wifi`, `not_set`. A closed clock does not write `synology.state`. Other syno faults write that file when the config directory already exists. The command does not create a missing config directory. `fault clear` clears syno, wifi, and clock and removes an injected `synology.state`.
- `fault wifi`: `down` / `no_wifi` / `link_down` force link down; `radio` / `radio_down` fail scan start; `empty` / `none` / `no_networks` finish a scan with zero rows; `open` and `hidden` inject one AP; `no_dhcp` / `no_address` replace a delivered connect result with unreachable; `no_ntp` is stored and does not change connect. No fault leaves wifi as it is. `apply_fake` does not send these commands.
- `fault clock not_set` / `closed` / `clock_closed` makes the link check return clock-closed without replacing `pf_clock_test_hooks` (the flow harness owns that clock). `night` is stored. The product does not select `20d`. This plan does not change `ui/app.c`.
- `seed firstboot` writes `setup_done=0`. `seed source none` writes an empty `sources.txt`. `seed source synology` writes the Smith Photos row. Any other `[A-Za-z0-9_-]{1,32}` writes one row. `err` when the config directory is missing or the write fails. `PF_DEV_SEED` is applied from the sim and frame-dev opener and from the flow harness after `pf_app_init`. Unset does nothing. A value with a slash, or an existing file and no comma or semicolon, is a line file. Otherwise it is comma or semicolon separated.
- Replies stay one line: `ok`, `err`, `err overflow`, `err busy`.
- F13 and F26 stay pending while their spec text is still TBD or `[v6.9]`. Known-failing entries are removed only after a real run prints unexpected-pass. Product screen choice (06f vs 06t, 06tm vs staying on 06c, 05 vs 05b, slideshow vs 20d, the network-name keyboard) is not edited to force a pass.

## Units

1. Text queue, one-key step, poll cap. Files: `platform/dev_hook.c`, `platform/dev_hook.h`, `platform/dev_input.c`, `platform/dev_input.h`, `platform/dev_hook_ui.c`, `platform/fbdev_main.c`, `platform/sim_sdl.c`, `tests/flow_run.c` (`type_text` only), `tests/test_dev_hook.c`, `docs/HOOKS.md`.
2. `hold2` and the flow's fresh two-finger hold. Same hook files plus `tests/flow_run.c`.
3. Fault and seed, consulted from `backend/source_live.c`, `backend/wifi_wpa.c`, and `backend/backend_fake.c` under the define. Flow applies `PF_DEV_SEED` after boot and accepts a `fault` or `seed` step. Unit test covers the tokens, the state file, and the env var.

## Tests

- `make test` stays at 0 failures. The summary must not grow known-failing or hard fails. Pending may shrink only when a flow really passes.
- `tests/test_dev_hook.c`: queue before delivery, overflow leaves the queue unchanged, poll cap, `hold2` down then up, `err busy`, every `pf_synology_state_name` token, unknown token, wifi and clock getters, state file written and removed, seed and `PF_DEV_SEED`.
- `make frame-hook-check` and `make frame-dev`. `make frame` is rebuilt so the shipped binary matches these sources.

## Out of scope

Hardware, adb, fastboot, sunxi-fel, `<pf1007-workspace>`, push, edits to `synology.c` or TLS or secrets, and changing product screens to satisfy a known-failing flow.

## Lesson

Compile split, pump reentrancy, and the local synology name table: `~/.grok/lessons/pf1007-frame-flow2/dev-hook-compile-split.md`.
