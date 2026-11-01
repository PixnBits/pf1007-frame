# Test gates

Issue: https://github.com/PixnBits/pf1007-frame/issues/4

`make test` stays the host gate. It must not require qemu, and it must not start failing because the design tree is absent. `make diff` is the design gate and fails on a real pixel miss. Frame runtime behavior does not change.

## U1. Frame backend on the host

`wifi_wpa.c` and `backend_fake.c` both define `be_*`, so the frame backend is a separate binary, `pf1007-frame-host`. It links `ui/app.c` and `wifi_wpa.c`, talks to the same kind of mock socket as `tests/test_wpa.c`, and checks:

- `be_wifi_drives_link()` is 1, and a down link on a live slideshow becomes `20w` inside the 2-minute window
- an empty password sends `key_mgmt NONE`
- a missing supplicant socket opens `02e-wifi-none` with "Wi-Fi isn't working"
- `be_source_check_link` returns `BE_NOT_IMPLEMENTED`

## U2. Design diff is a gate

`tools/visual_diff.py` exits non-zero when a screenshot is missing, has no reference, or any channel differs by more than 16. `make test` does not run it. Day and portrait sheets stay on `make screenshots` plus `make diff`.

## U3. Sanitizers on the unit binary

`make test` runs `pf1007-test` again under ASan and UBSan with leak detection on, and again under ThreadSanitizer. The slideshow binary keeps `detect_leaks=0`.

The splash hold uses `move_px` 100000. That square overflows a 32-bit int, so this gate keeps `move_limit` in `input/input.c` multiplying in int64. On-screen distances still do not cancel the hold. The watchdog test shares `g_abort_n` with the watch thread. Those accesses stay atomic so TSan can remain in this gate.

## U4. NEON JPEG, off the default gate

`make jpeg-neon-check` decodes `out/test-photos/small.jpg` with the host library and the armhf NEON library and compares the raw pixels. It is not part of `make test`.

## U5. Frame wait loop

`platform/frame_wait.c` is the arm and poll the fbdev loop already performs. Tests drive it with a timerfd and a `SIGTERM`. A partial logical rect goes through `pf_present_logical` and lands on the 270 map.

## U6. Wall-clock ceilings

The ASan trace still checks event order and flush counts. `since_touch_up_ms` is printed and does not fail the run. The rotate bench already prints and does not fail.

## U7. Parser properties

Code length on share links, BSS `\xNN` bytes, and EXIF orientations 1 through 8 are checked by loops beside the existing hand cases. One solid JPEG is decoded, letterboxed, and checked at a known panel pixel.
