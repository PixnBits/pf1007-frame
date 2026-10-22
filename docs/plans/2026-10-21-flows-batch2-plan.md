# Batch 2 flows

Spec of record: `docs/flows/FLOWS.md` and `docs/flows/RULINGS-v6.9.md` (v6.9).

Wrong outcome: the host runner bypasses the fbdev dev-hook UI path, a Wi-Fi join hook exists outside `PF_DEV_HOOK`, `known-failing.txt` grows, household data lands in the repo, a device is touched, or `make test` is not green.

## Decisions

- Stop skipping v6.9 in the runner (title early-return, per-step skip, end-of-run `flow_has_v69`). Keep parser `title_v69` / `flow_has_v69` so the F18 unit check stays green. F16 step 6's literal "[v6.9]" must not skip the step.
- Borrow layouts. Do not regenerate `layout.json`. 38 family borrows 08. 37 family borrows 02. Report `30p2` only through the hook / `view_screen`, never `pf_app_test_screen`.
- Settings page 2 keeps the tested About (`set.sources`) and Restart (`set.wifi`) rows. Unhide the other three landscape rows only when `g_set_page > 0` and use them as Time zone / 12-hour / 24-hour. Alias fallbacks are conditional (`set.about` falls back to `set.sources` only when the current layout has no `set.about`).
- F19 "set.screen path" is page.prev, then the real page-1 `set.screen`.
- Zone and format live in `time.txt` (`zone=`, `format=12h|24h`). Default zone is the spec example `Europe/Berlin`. Orientation stays `orientation.txt` (`enabled` unchanged, `fixed=R0|R90`). Do not add keys that break `prefs.txt` int parsing. Do not change `screen_value_text` (asan expects theme words).
- Portrait layout applies to 30 and 34 when `g_portrait` is set, so the back tap hits. Other screens stay on the landscape layout.
- `fault wifi joined <ssid>` is parsed with spaces in the SSID, stored only under `PF_DEV_HOOK`, and injected in `wifi_wpa.c` (`be_wifi_status` / `be_wifi_link_up`). F26 prepare issues it before the wifi snapshot. Example SSID is `Smith Home`. Prod `make frame` must not contain the command.
- 02o, 03n, 06z, 11v are placeholders borrowed from the nearest layout, marked in comments. Do not add `11v` to the parser token list and do not change `rec.prev` in-place rollback (F28 and the recovery test).
- F02 stays in `known-failing.txt`. The list may only shrink. A still-looking row after the first passive pass contradicts `tests/test_task4.c`.
- Host taps stay `tap_id` → `pf_dev_input_xy` → `pf_dev_hook_exec("tap X Y")` → `pf_dev_hook_ui_pixel`.

## Units

1. Runner runs v6.9 steps. Align and open 30p2, 32, 33, 34, 35, 37*, 38*, 08, 08n. Prepare lands F16–F21 on settings (page 2 when the first token is 30p2). F20 is not slideshow-only.
2. Page-2 time format and time zone rows. 33 screen and colors. 34 rotation writes `orientation.txt` and portrait.
3. 38 / 38u / 38e / 38h night time. Sleep steppers move the window by 15 minutes. 38e disables done. 38u done returns to 08.
4. 37 / 37p2 / 37r / 37c time zone, intercepted before the wifi list handlers.
5. `fault wifi joined` at the wifi_wpa boundary, plus the hook test and HOOKS row. F26 prepare uses it.
6. Placeholder comments and 11v borrow. Runner phrases for the new steps (back to 30p2, set.screen path, step off, Detroit, UTC).

## Tests

- `rm -rf out` then `TMPDIR=$(mktemp -d) make test` exits 0 with 0 failures, run alone.
- `make frame-dev` and `make frame-hook-check` succeed when the docker toolchain is present.
- `tests/check_dev_hook.sh` still passes. F02 remains the only known-failing entry.

## Out

- F02 still-looking after the first passive scan.
- Regenerating `layout.json`.
- `synology.c`, `wpa_ctrl.c`, wpa-gen, timeset, tls, timepol, install manifest/scripts, secrets, `source_live.c`.
- Device access (`adb`, `fastboot`, `sunxi-fel`). Push.
