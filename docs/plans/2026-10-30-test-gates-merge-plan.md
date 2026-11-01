# Test-gates merge

Merge `origin/main` (`9aba527`) into `test-gates`. Main's behavior and tests stay. From `257fd96` ("Host test gates for the frame backend, sanitizers, and parsers"), keep only host gates main does not already run. `tests/flows/known-failing.txt` is main's file and is not extended.

`pf_frame_wait_ex` is the same arm, fd order, and `poll` as main's fbdev loop, including the wpa monitor fd when it is not the command fd. The shipping loop calls it. `input/input.c` squares `move_px` in `int64_t` so the splash hold (`move_px` 100000) is defined under UBSan. Distances on the panel still do not cancel that hold.

The unit ASan/UBSan and TSan binaries link the same extra objects and `--wrap` set as `pf1007-test` (`dev_hook.o`, `TMP_WRAP`). Stop flags and mock listen fds use atomic accesses on main's control flow so that TSan run is defined. `https_hold`, the dial hook, and the clock/link wake stay main's.

## Dropped

Each row is a branch part that does not land. The third column is the main commit and file that already covers it.

| Part | What was dropped | Covered by |
| --- | --- | --- |
| Wall-clock ceiling removed | `tests/test_touch_asan.c` used `CHECK(since_up >= 0)`. `docs/LATENCY.md` said the host total is printed and does not fail the run. | `e548bd9` `tests/test_touch_asan.c` (`CHECK(since_up >= 0 && since_up < 2000.0)`) and `docs/LATENCY.md` (the host total stays under 2000 ms). Both are still on `origin/main`. |
| `pf_poll_bound_ms` source check removed | The ready test no longer looked for `pf_poll_bound_ms` in `platform/fbdev_main.c`. | `8df89ae` `tests/test_main.c`. `platform/fbdev_main.c` still calls `pf_poll_bound_ms`. The `pf_frame_wait` checks are an added gate, not a replacement. |
| Channel threshold reimplemented | No second comparator. The branch exit uses the percentage main already prints. | `e6ad1d0` `tools/visual_diff.py` (`THRESH = 16`). The kept piece is the non-zero exit only. |
| Old Synology wait | Branch `sleep_ms(int)` and its atomic loop, written against the pre-clock service thread. | `ee6171d` `src/sources/synology.c`: `pf_synology_wait_ms`, the `PF_TEST` dial hook, and wake on link-up and on the clock. |
| Old mock server | Branch `tests/mock_net.c` (atomic fds on the earlier server, no hold, no NX name, no redirect date). | `0f6febc` `tests/mock_net.c` (`https_hold`); `9f2b195` (NX name `nx.test.local` and redirect replies); `fdecec3` (redirect helper); `ee6171d` (`Date` on mock replies); `9aba527` (fixed CA dates the mock serves). |
| Open-network socket command | The host gate required a datagram reply containing `key_mgmt NONE`. | `25d9aa7` `tests/test_wpa.c`. An empty password writes `secrets/wifi.conf` with `key_mgmt=NONE` and no `psk=` line. |
| Slideshow chip hides at 130 s | The host gate expected `20-slideshow` at launch, `20w-no-wifi` at t0+120000, and a return by t0+130000. | `0f6febc` `photo/slide.c` (20w stays for the whole outage) and `tests/test_task2.c` (`pf_slide_view` stays `PF_VIEW_WIFI` at 120000 and at 130000). |

`tests/flows/known-failing.txt` matches `origin/main`. No flow id was added.

## Kept gates

Revert a gate by deleting only the pieces named here and leaving main's recipe, tests, and behavior in place.

### U1. Frame backend on the host

`make test` builds and runs `out/bin/pf1007-frame-host` (`tests/test_frame_host.c`, `FRAME_HOST_SRCS`). The generic `out/obj/framehost` objects are compiled with `-DPF_SCREENSHOTS -DPF_TEST`, because `ui/app.h` puts the headless hooks behind `PF_TEST` or `PF_DEV_HOOK`. It checks link ownership (`be_wifi_drives_link() == 1`), `02e-wifi-none` with "Wi-Fi isn't working" when the control socket is absent, and a down link finishing the live check as `BE_LINK_NO_WIFI` without writing the share secret.

Revert: drop `pf1007-frame-host` from the `test` recipe and phony dependencies, delete `FRAME_HOST_SRCS` / `FRAME_HOST_OBJS` and the `out/obj/framehost` rules, and delete `tests/test_frame_host.c`.

### U2. `make diff` fails on a miss

`tools/visual_diff.py` `gate()` returns 1 when a screenshot directory is missing, a sheet has no reference, any compared percentage is above 0, or nothing was compared. Review-only and removed sheets stay successes. `make test` does not run it. The 16-level compare stays main's `THRESH`.

Revert: delete `gate()` and return 0 from `main()`, and drop the README sentence that says a miss fails the command.

### U3. Sanitizers on the unit binary

`make test` runs `pf1007-asan-unit` (ASan and UBSan, `detect_leaks=1`) and `pf1007-tsan` after the plain unit binary. The slideshow binary stays `detect_leaks=0`.

Supporting pieces, reverted with this gate: `move_limit` in `input/input.c`; atomic `g_abort_n` / `g_abort_code` in `tests/test_main.c`; atomic `g_stop` in `src/sources/synology.c` and `src/net/timesync.c`; atomic stop, `https_hold`, and listen fds in `tests/mock_net.c`; atomic `g_now`, `g_sets`, and `g_allow_set` in `tests/test_net.c`; `g_log_mu` around the shared log in `tests/test_net.c`.

Revert: remove both binaries from the `test` recipe and delete their link rules. Restore the `int` product in `input/input.c` and the plain stores for the abort counter, both `g_stop` flags, the mock fields, and the clock hook and log buffer in `tests/test_net.c`.

### U4. NEON JPEG, off the default gate

`make jpeg-neon-check` runs `tools/jpeg_neon_check.sh` and `tools/jpeg_pixels.c`. It is not a dependency of `make test`.

Revert: delete the phony target, the two tools, the `out/bin/pf1007-jpeg-pixels` rule, and the README lines for the target.

### U5. Frame wait

`platform/frame_wait.c` arms the timerfd and polls. `tests/test_main.c` `test_frame_wait` covers disarm, fd order, the monitor slot, and `SIGTERM` during the wait. `tests/test_present.c` `partial_rot_pixel` checks a 2×2 logical rect on the 270 map.

Revert: put `poll_ms` and `arm_timerfd` back inline in `platform/fbdev_main.c` (as on `origin/main`), stop compiling `platform/frame_wait.c`, delete `test_frame_wait` and `partial_rot_pixel`, and drop the `pf_frame_wait` source checks. Keep the `pf_poll_bound_ms` source check.

### U7. Parser properties

Loops beside main's hand cases: share-link code length 0..70 in `tests/test_source.c`; BSS `\xNN` bytes stepped by 17 in `tests/test_wpa.c`; EXIF orientations 1..8 plus the 0 and 9 clamp in `tests/test_task2.c`; one solid JPEG letterboxed to a known panel pixel in `test_jpeg_panel_pixel`.

Revert: delete those four blocks and their call sites. Main's hand cases stay.

## Checks

- `TMPDIR=$(mktemp -d) make test` exits 0. The plain, ASan/UBSan, and TSan unit summaries report 0 failures. Output includes `frame host ok`. `known-failing.txt` is unchanged.
- `tests/test_touch_asan.c` still has `CHECK(since_up >= 0 && since_up < 2000.0)`.
- `make frame-hook-check` exits 0.
- `rm -rf out && make frame-dev` exits 0.
