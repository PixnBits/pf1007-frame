# Tester follow-ups for automatic rotation

Overrides the scale, debounce, and quiet bullets in `docs/plans/2026-10-30-0628-feat-auto-rotation-plan.md`. Other decisions in that plan stay.

## Goal

Shipping `make frame` links `pf_app_set_portrait` and does not link `pf_app_test_set_portrait`. The sc7a20 reader follows a real sysfs device symlink, converts raw counts with `in_accel_scale` (per-axis overrides the shared file), and treats a pose as steady only when every sample in the 1.5 s window was steady. `tests/test_touch_asan.c` queue case stays on p3.

## Wrong if

- `accel_poll` or `write_orient` calls `pf_app_test_set_portrait`, or the non-test frame link fails.
- `pf_accel_set_root` is compiled outside `PF_TEST`.
- A symlink `bus/iio/devices/iio:deviceN` → `../../../devices/...` is reported absent. A link whose realpath is outside `<root>/devices/` is accepted. A symlinked `name` or raw file is followed.
- Thresholds stay in raw counts, so a ±4 g scale (about 500 counts/g) never qualifies.
- Two samples 1500 ms apart rotate, or an unsteady sample in the window is ignored.
- Raw text is accepted with leading space, trailing junk, or an empty body. `strtol` is not the parser.
- A successful poll readdir's `iio:deviceN`. A failed read rescans immediately, or never rescans.
- The p3 assertion or `tests/flows/known-failing.txt` is edited to go green.
- More than one commit, or a push, rebase, or force.

## Decisions

- The shipping setter is `pf_app_set_portrait`, defined without `PF_TEST`. `pf_app_test_set_portrait` stays a `PF_TEST` alias. `tests/check_frame_hook.sh` (already the last step of `make test`, which runs `make frame`) requires the defined text symbol in `out/frame/pf1007-ui` and rejects the test alias.
- `pf_app_test_quiet` stays false while any show slot is still in flight. A neighbour request does not hold the worker scratch until the thread starts, and `pump()` was returning in that gap. The next swipe then missed the cache, the centre tap dropped the queued step, and the landed photo was p2. The poll still runs only when automatic is on. It does not run in the queue test: that launch has no `orientation.txt` and no accel root.
- Device discovery is unchanged: `realpath` of the bus symlink must land under `<root>/devices/`. The kernel link from `bus/iio/devices` is `../../../devices/...` (three levels). The test asserts that target and that the device is found. It does not expect the old not-found result.
- Absent scale files mean 1000 counts = 1 g, and `pf_accel_read` returns that number unchanged. A present `in_accel_{x,y,z}_scale` overrides `in_accel_scale` for that axis. The text is a plain decimal (IIO `INT_PLUS_MICRO` / `NANO`). Milli-g is `raw * scale / 9.80665 * 1000`, rounded half away from zero, and rejected above 4096. The product is computed with uint64 limbs. armhf gcc has no `__int128`. Junk, empty, symlink, or non-regular scale fails the read. ENOENT is "absent", not failure.
- Raw integers use `strtol` base 10, no leading space, optional one `\n` or `\r\n`, full consume, `|v| <= 4096`. `-0`, `+1000`, leading zeros, and CRLF are accepted.
- The classifier stores the window start and the previous sample time. A gap over 500 ms (two poll periods) restarts the window. A non-candidate, a pose change, a blocked sample, or a clock step backward clears it. Switching still needs 1500 ms from the start. UI tests step the fake clock by 250 ms.
- The open directory fd and its relative path are kept. Success does not readdir. `read` failure (not a parse failure) backs off for 3 s of `CLOCK_MONOTONIC`, then rescans.

## Tests

- Hook check: shipping nm has `pf_app_set_portrait` and not `pf_app_test_set_portrait`.
- Symlink: readlink is `../../../devices/platform/iio:deviceN` and present is 1.
- Scale: no file returns raw; `0.00980665` (2 g) and `0.0196133` (4 g); per-axis override; junk and a symlinked scale fail the read.
- Parse: `-0`, `+1000`, `0100`, CRLF accepted; leading space, trailing junk, empty, overflow rejected. Junk does not start the 3 s backoff.
- Window: dense samples switch at 1500 ms; a 1500 ms gap does not; a flat sample resets.
- Cache: after a good read, removing the bus symlink still reads; a failed raw read does not see a replacement device until 3 s have passed.
- App rotation idles every 250 ms across the 1500 ms hold. The p3 check is unchanged.

## Lesson

`~/.grok/lessons/pf1007-autorot/quiet-before-prefetch.md` — quiet must wait for in-flight neighbour decodes, and `PF_SOURCE_DATE_EPOCH` objects must be rebuilt together.
