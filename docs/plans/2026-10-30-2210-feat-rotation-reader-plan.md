# Rotation reader, four poses, kickstand portrait

## Goal

Automatic rotation must not stall the main loop, must reach all four poses, and fixed Portrait must use the kickstand transform. One commit. No device access, no stage2 change, `orientation.txt` tokens stay `fixed=R0|R90`.

## Decisions

- A reader thread does ODR setup and blocking raw reads. `accel_poll` only copies the latest sample. The same sequence is not fed again. A sample older than 2000 ms, a failed read, or no sample cancels the candidate. Stale samples never rotate.
- ODR choice is the lowest listed rate at or above 20 Hz (3 axes at about 6/ODR, cap 0.3 s). With `1 10 25 50 100 200 400 1600` that is 25. A current listed rate already at or above 20 Hz is left alone. Failure is one stderr line and is never fatal.
- Reader pace is about 800 ms between 3-axis reads, or about 1 s when idle. It runs while the process is up, reads only when Automatic is armed and the test build is not scripted, and is joined on shutdown and test close. It does not touch the photo worker heartbeat.
- Poses: `-X` R0 (`LV_DISPLAY_ROTATION_270`), `-Y` R90 (`LV_DISPLAY_ROTATION_0`), `+X` R180 (`LV_DISPLAY_ROTATION_90`), `+Y` R270 (`LV_DISPLAY_ROTATION_180`). R180 panel pixels are the R0 panel rotated 180. R270 is the R90 panel rotated 180. The flip is at present time so the photo cache stays landscape versus portrait.
- `pf_app_set_portrait(0|1)` stays R0 and R90. The file token `fixed=R90` applies R270. Automatic started from that token begins at R270. Touch and the dev hook follow the real rotation. R90 and R270 use portrait layouts.
- Host tests script samples into the cache so the fake clock still drives the window. A blocking read injection lives inside `pf_accel_read`, before the device lock.

## Out of scope

IRQ, stage2, `tools/frame/pf-standalone.proposed.sh`, `mkrd*.sh`, `<pf1007-workspace>`, third-party trees, push or rebase.

## Tests

- Classifier: four poses, flat/tie/weak still rejected, 1500 ms gap switches, gap over 2000 ms restarts, 1100 ms cadence switches by 2200 ms.
- App: held pose sets LVGL rotation, logical size, and touch rotation. R180/R270 present matches a 180 flip. Sequence R0, R90, R0, R270, R180, R0, R270, R180.
- Fixed Portrait matches Automatic `+Y`. Boot `fixed=R90` is R270. Portrait then Automatic while `+Y` does not move.
- Stall: each `pf_app_idle` under 100 ms, supervise check stays 0, no rotation from a stale sample.
- ODR fake sysfs: 1 becomes 25, 100 is not written, lowest qualifying rate otherwise, write and parse failures log once and do not exit.

## Risks

- `pf_app_set_portrait(1)` must not become R270 or the portrait suite breaks.
- A same-sequence poll must not reset the 1500 ms window.
- `present()` must not take the device lock on the hot path while the reader holds it across a raw read.
