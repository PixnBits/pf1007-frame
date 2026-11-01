# Automatic rotation from the sc7a20 accelerometer

## Goal

Screen 34's Automatic choice turns the picture when a named accelerometer is present. The picture stays put when the reading is flat, ambiguous, unverified, out of range, or a finger is down.

## Wrong if

- Automatic is selectable with no `sc7a20`, or stays disabled when that device is present.
- A fixed `iio:device` index is opened, a link outside `<root>/devices/` is followed, or a symlink `name` or raw file is followed.
- `pf_accel_present` walks sysfs on every call, or the frame binary contains `pf_accel_set_root`.
- Choosing Automatic rewrites `fixed=`. Choosing Landscape or Portrait leaves `enabled=1`.
- Boot with `enabled=1` ignores the file. A missing file forces the panel to landscape.
- `-Y` (right edge down) does not use the existing R90 present and touch path.
- `+Y` (left edge down) or unverified `+X` turns the picture.
- The picture turns while a finger is down, during setup, or on a keyboard.
- Touch mapping for an automatic portrait differs from the fixed Portrait choice.
- `tests/flows/known-failing.txt` grows. `--screen` pixels change.

## Decisions

- `platform/accel.c` scans `<root>/bus/iio/devices/iio:deviceN`. That entry is a symlink. `realpath` must land under `<root>/devices/` (a real directory). The frame root is `/sys`. `pf_accel_set_root` exists only in `PF_TEST` builds (`tests/check_frame_hook.sh` rejects the symbol in `out/frame/pf1007-ui`). Other builds stay absent. The found directory fd is cached. `pf_accel_present` does not rescan. A failed raw read may rescan, at most once every 3 s. `name` and `in_accel_*_raw` stay `O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK`, then `fstat` requires `S_ISREG`. One bounded read. Strict signed integer. `|v| > 4096` fails. Several matches: lowest `iio:deviceN` index (`iio:device2` before `iio:device10`). One stderr line, `pf1007: more than one sc7a20`, the first time more than one matches.
- 1000 counts is 1 g. A candidate needs `|axis| >= 600` and a lead of at least 200 on each other axis, then 1500 ms on an injected clock. The UI samples from `pf_app_idle` and wakes every 250 ms only while automatic is on and a device is present. No thread.
- `-X` → R0 (`LV_DISPLAY_ROTATION_270`). `-Y` → R90 (`LV_DISPLAY_ROTATION_0`). R90 present is identity, so portrait bottom is the landscape right edge, which is right-edge-down (`-Y`). `+Y` would need a 180° portrait. `g_portrait` is one flag, portrait present is unrotated, and touch is only R0 or R90, so `+Y` keeps the current orientation. `+X` is unverified and keeps the current orientation.
- Flat, ambiguous, below threshold, a failed read, and a blocked sample drop the candidate. Blocked means a finger (`lv_indev`, contact count, two-finger hold, or a button hold), blank, splash, a pinned screenshot, setup not done, a keyboard (03, 03n, 06k, 06kp, symbols), or a live screen that is not the slideshow or that lacks both layouts. Settings stay put.
- `g_orient_auto` is `enabled`. `g_orient_r90` stays the last fixed choice. `g_portrait` is the panel. Automatic does not write the file again when the panel turns. Screen 30 page 0 reads `Automatic` from the flag. While automatic is on, screens 30 and 34 follow the panel so the chrome matches the glass. Otherwise they stay on `g_orient_r90`.
- The file is applied in `leave_splash` and `pf_app_test_launch`. Splash and `--screen` stay landscape pictures. The unavailable note is hidden on the live path only when a device is present. `rot[0]` is a disabled layout element. The live render promotes it to a hit only when `hit_off` says the device is present. Screenshot opts leave `hit_off` null, so the row stays a non-target and the pixels stay the layout.
- `pf_app_test_quiet` stays false while automatic is on and a device is present, because the wake is 250 ms and quiet requires a deadline of at least 1 s. The shipping path turns the panel with `pf_app_set_portrait`. `pf_app_test_set_portrait` is a `PF_TEST` alias for tests.

## Tests

- Reader: wrong name, numeric order (`iio:device2` before `iio:device10`) and one log line, cached directory kept when a lower index appears, no rescan in the same breath as a failed read, missing, garbage, out of range (4096 kept, 4097 rejected). Real layout: `<root>/devices/.../iio:deviceN` is a directory and `<root>/bus/iio/devices/iio:deviceN` is a symlink to it. A link outside `<root>/devices/` is rejected. A symlinked `name` or raw file is rejected. A fifo raw file that contains a valid count is rejected.
- Classifier: `-X`, `+Y` keep, `-Y` → R90, `+X` keep, flat, ambiguous, below threshold, 1499 ms not yet, 1500 ms switches, blocked time does not count.
- UI: Automatic off without a device and on with one, `enabled=1` keeps `fixed=`, boot honours `enabled=1`, no switch while a finger is down.
- App (`tests/test_touch_asan.c`, `auto_app_rotation`): `pf_accel_set_root` plus `pf_app_test_set_clock`. Automatic on, `-Y` held 1500 ms becomes portrait (`auto_app_neg_y_portrait`), `-X` held 1500 ms becomes landscape (`auto_app_neg_x_landscape`), a finger down blocks and the same `-Y` applies only after release (`auto_app_finger_blocks`).

## Revert check

Do not commit these edits. Restore the file after each run. `auto_app_rotation` keeps going after a failed name, so each name below is reported on its own.

1. In `ui/app.c`, replace `accel_poll` with this stub:

```c
static void accel_poll(int64_t t) {
    (void)t;
}
```

`SOURCE_DATE_EPOCH=$(date +%s) make test` then fails these names in `tests/test_touch_asan.c`:

- `auto_app_neg_y_portrait`
- `auto_app_neg_x_landscape`
- `auto_app_finger_blocks`

2. Restore `accel_poll`. Replace `orient_blocked` with this stub:

```c
static int orient_blocked(void) {
    return 0;
}
```

The same run fails `auto_app_finger_blocks`. The `-Y` and `-X` names still pass.

## Files

- `platform/accel.h`, `platform/accel.c`
- `ui/app.c`, `ui/app.h` (`pf_app_set_portrait`; `pf_app_test_set_portrait` is a `PF_TEST` alias)
- `tests/test_accel.c`, `tests/test_main.c`, `tests/test_touch_asan.c`, `tests/check_frame_hook.sh`, `Makefile`
- `docs/HOOKS.md`, `docs/OPEN_QUESTIONS.md`
