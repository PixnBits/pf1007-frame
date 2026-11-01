# F01 Start stays off until a cached photo, and a later photo is adopted

## Goal

FLOWS.md F01 steps 10–12 match the frame. Start on 09 is disabled until at least one user photo is cached. A photo that appears in the user directory while the UI is running is adopted, so Start enables on 09 and 20e enters the slideshow without a tap.

## Wrong if

Start on 09 still starts the show with an empty library, or a user photo is added only while the built-in samples are on screen.

## Decisions

- Disabled Start uses the existing primary-button off paint: `action_off` fills `PF_C_SURFACE_2` and the label uses `PF_C_TEXT_3`. The control stays hittable. The click returns before `note_tap` and does not set `setup_done`. Welcome's Start is a different screen and stays enabled.
- Cached means `pf_show_count(g_photos) > 0` or `pf_dir_has_photos(g_photo_resolved)`. The last paint records that predicate. A later sync sets dirty when 09 disagrees with it, so the button enables on the next render.
- `pf_show_sync` stays retire-only. `pf_app_sync_library` offers the user directory after that sync whenever the directory has photos, including when the show is not on samples. Dedup is the existing land-path check.
- When that offer takes the count from 0 to more than 0 and `g_screen` is `20e-no-photos-yet`, sync calls `enter_slideshow`. Samples are not left merely because a user file was offered. The 0-to-N check lives inside sync, because the touch service syncs before the gesture.
- Idle already drains the inotify watch and calls sync. That path, not a tap, is what must adopt the file within a few seconds.
- The host F01 runner must not seed the jpeg before the show opens. Step 10 asserts a disabled Start tap stays on 09. The photo is seeded after the UI is on 09, and the runner waits until Start enables. After end_state, one extra case relaunches onto 20e with an empty defaults directory, seeds a photo, and requires the screen to leave 20e with no tap.
- `ui/app.c` is not in `pf1007-test`. The unit reproduction is in the asan touch harness, once, in landscape.

## Files

- `ui/app.c`, `ui/app.h`
- `tests/flow_run.c`
- `tests/test_touch_asan.c`

## Out

Security files, `tests/known-failing.txt`, the retire-only contract of `pf_show_sync`, and any dev-hook symbol outside `PF_DEV_HOOK`.

## Tests

`make test`, which includes the flow runner and `tools/check_frame_hook.sh`. F01 and the other flows pass.

## Lesson

`~/.grok/lessons/pf1007-frame-f01-photo/f01-start-and-adopt.md`
