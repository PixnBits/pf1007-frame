# Overlay wake text (20d)

## Goal

When 20d is painted, `note.title` is `The screen is off until <wake>` from `sleep_on_min` and `time.txt` format. That includes the slideshow overlay, where `g_screen` stays the slideshow id.

Wrong if full-screen screens change their live strings, a new `_test_` symbol appears in `frame-dev`, or `test_20d_wake_from_prefs` stops passing.

## Decision

- `g_drawn` is the layout id chosen for this paint. `set_screen` points it at `g_screen`. `pf_app_render` overwrites it with the id it actually paints (slideshow/overlay, symbols, full screen, splash, pin, room-chip shortcut). The same-photo early return leaves `g_drawn` alone.
- `live_screen_text` / `live_hide` use `g_drawn` only for ids the slideshow path can paint without `go()`: `20d-dark-off-note` and `20e-no-photos-yet`. Every other screen still keys on `g_screen`.
- The room-chip shortcut must not skip 20d. It already skips the same-photo shortcut when `g_night_note` is set.

## Tests

Host checks in `tests/test_live_text.c` (already called from the ASan UI runner):

- `test_20d_overlay_wake_24h`: photos up, `g_screen` is not 20d, night touch, render, title `The screen is off until 19:14`.
- `test_20d_overlay_wake_12h`: same path, `until 7:14 PM`.
- `test_20d_overlay_midnight_noon`: 0 and 720 in both formats (`12:00 AM` / `00:00`, `12:00 PM` / `12:00`).
- `test_20e_overlay_count`: launch an empty catalog, `pf_app_test_show_layout("20-slideshow")` so `g_screen` stays off 20e, script progress, render. `empty.count` is `40 of 80`. Do not unlink the shown photo: reconcile retires it and the count stays above 0.

## Out

No new hooks, no third-party code, no edits to init, `mkrd-blind.sh`, `known-failing.txt`, or `visual-diff-allow.txt`.
