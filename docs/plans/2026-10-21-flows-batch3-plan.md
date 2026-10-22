# Batch 3 flows

Spec of record: `docs/flows/FLOWS.md` and `docs/flows/RULINGS-v6.9.md` (v6.9). On-frame result at e162df2: 17 pass, 11 pending.

Wrong outcome: hook code outside `PF_DEV_HOOK`, a change to tls, timepol, timeset, install manifest/scripts, `backend/wpa_ctrl.c`, secrets handling, `source_live.c`, or `synology.c`, `known-failing.txt` growing, household data in the repo, the host runner leaving the fbdev dev-hook path, a device touched, or `make test` not green.

## Decisions

- `hold X Y MS` is one contact for `MS` ms and shares the hold2 busy slot. The UI callback gets `n=1` and also presses the LVGL hook pointer, so a button long-press runs. `hold2` stays `n=2` and does not press that pointer. A button hold does not start, and an active one cancels, when two contacts are down.
- The host runner issues `hold` for a one-finger button hold (F10 steps 7–8, F21 step 3, F28 `prev.hold`) and keeps `hold2` for two fingers. Both go through `pf_dev_hook_exec` and the same pump as `fbdev_main`.
- `fault wifi connect ok|wrong|unreachable` is its own mode. It does not clear scan or `joined` faults. `fault clear` clears it. While it is set, `be_wifi_connect` and `be_wifi_forget` in `backend/wifi_wpa.c` return without calling `pf_wpa_*`. `ok` reports link up for the requested SSID after the connect is allowed to finish. `wrong` is `BE_WRONG_PASSWORD`. `unreachable` is `BE_UNREACHABLE`. Cancel before that drops the pending result and leaves the previous link.
- On `PF_TARGET_FRAME` only, any armed wifi fault also fakes connect and forget when no explicit connect mode is set. `example-pass-123` and an empty password succeed. Any other password is wrong. The host runner does not get that default, so scan faults and `joined` do not skip `fake_wpa`.
- The runner arms `fault wifi connect ok` for F03, F14, and F26, and switches `ok` / `wrong` when F01, F04, and F14 type `example-pass-123` or `wrong-pass-999`. F02 stays on `fake_wpa` and in `known-failing.txt`.
- A pinned screen whose id starts with `08` gets click, press, and option handlers. `g_pin` stays set for every other screen. `go()` still clears the pin on navigation.
- `seed boothold` / `PF_DEV_SEED=boothold` holds the splash on B1 after load finishes. `release` clears it. A two-finger recovery hold still reaches 11 without `release`. F28 seeds it before boot and calls `boot_finish`, then `release` after the recovery hold.
- `zone=` is shown only when every character is in `[A-Za-z0-9_+/-]`, the value has no `..`, and it fits `g_zone`. Otherwise the displayed zone stays `Europe/Berlin`.
- `joined_ssid_ok` rejects a leading space with `if`, not `while`. 32 characters is ok. 33 and a trailing space are `err`.
- The runner checks a few visible quotes on settings and time rows (`24-hour`, `12-hour`, `22:00` with `07:00`). Other quotes stay unchecked.

## Units

1. `hold` command, two-contact refusal, runner use.
2. Connect/forget fault, frame-dev default, runner use on F01, F03, F04, F14, F26.
3. Pinned 08 accepts taps.
4. `boothold` and `release`, used by F28.
5. Zone check and SSID `if`, with tests.
6. Quoted settings/time labels in the runner.

## Tests

- `rm -rf out` then `set -o pipefail; TMPDIR=$(mktemp -d) make test` exits 0, run alone.
- `tests/check_dev_hook.sh` passes. `known-failing.txt` stays F02 only.
- F12 may stay pending. F02 stays known-failing.

## Out

- `backend/wpa_ctrl.c`, secrets writes, `source_live.c`, `synology.c`, tls, timepol, timeset, install manifest/scripts.
- Device tools. Push. Copying a lab SSID into the repo.
