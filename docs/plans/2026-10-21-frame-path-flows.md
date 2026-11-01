# Frame path for F08, F22, F25, F27

Spec: `/tmp/pr8/FLOWS.md`, RULINGS v6.9. Logs: `~/pf1007/logs/flows-8360bea/`. Do not commit. Keep the uncommitted CISO rundir work. Do not touch a device.

Wrong: a host-only fake, a different event loop than `fbdev_main`, or dropping the CISO diff.

## Causes

- F08. `fault clock not_set` makes `pf_dev_fault_take_link` return `BE_LINK_CLOCK` at once (`platform/dev_hook.c`). `finish_link_check` stays on 06c only when `pf_clock_ready()` is false (`ui/app.c`). The frame clock is already set, so the UI opens 06tm. The host zeros the wall clock instead of arming that fault.
- F22. The settings hold is `pf_app_mt_frame`, not the hook pointer. `open_settings_from_hold` still sets `wait_until_release` on every pointer (`ui/app.c`). The Done `hook_pixel` press is ignored and its release only clears the flag (`lv_indev.c`). The host swallows that release on the touch indev, which is still down.
- F25. Settings `sources_home` refuses 05b, and idle only promotes `05-sources`. `pf_source_live_status` is PROBLEM only when the source owns `secrets/synology.conf`. `seed source synology` writes `sources.txt` and no secret, so the fault file is ignored. The host writes the secret and opens setup 05.
- F27. `20x-sample-photos` has no `zone.centre` hit. `hook_pixel` only feeds LVGL, so the centre tap is not a zone tap. The 10 s sample chip can also rebuild between press and release and drop CLICKED. A later tap opens the bar as `20x-sample-photos-bar`. The harness wants 20t. The host plants a user photo and taps through the touch socket.

## Changes

- Clock fault counts as closed even when the wall clock is ready. 06c holds, then 06z at 30 s.
- Arm `wait_until_release` only on a pointer that is pressed. A hold that is already up does not swallow the next tap.
- Synology seed writes the share secret. A problem source opens 05b from setup and from Settings.
- A hook tap is a layout-point contact on `pf_app_mt_frame`, then the same LVGL read as the frame. The controls band is 20t, including a sample. Night touch is `fault clock night`.
- The flow binary links `dev_hook_ui.c`. Its loop pumps that hook with the app clock, and the four faults go through `fault` / `hold2`, not a private wall clock or `pf_app_test_night_touch`.

## Check

`make test` with a fresh `TMPDIR`: 9 pass, F02 known-failing, 0 fail.
