# Test-gates merge

Merge `origin/main` (`9d7eef4`) into `test-gates`. Main's behavior and tests stay. From `257fd96` ("Host test gates for the frame backend, sanitizers, and parsers"), keep only host gates main does not already run. `tests/flows/known-failing.txt` is main's file and is not extended.

`9d7eef4` is `16f20d0` (light sensor), `3dbcc44` (dev hook pump budget and peer uid), and `9d7eef4` (accel reader). None of those commits add a frame-host binary, a non-zero `make diff` exit, unit ASan/UBSan or TSan binaries, `jpeg-neon-check`, `pf_frame_wait`, or the parser loops below. Those six gates stay. Nothing further was dropped.

This branch includes the merge of `origin/main` at `120c4fe` (PR #53). The single-instance lock stays in `platform/fbdev_main.c`: `pf_single_acquire` runs before the dev hook, the framebuffer open, and the input open.

## Shipped code

Product changes on this branch relative to `origin/main`, from `git diff origin/main...HEAD`. The #53 merge above is main's lock, not one of these three.

The fbdev poll loop moved into `platform/frame_wait.c`. `platform/fbdev_main.c` no longer has `poll_ms` or `arm_timerfd`, and it no longer fills the poll slots inline. The loop calls `pf_frame_wait_ex` with the touch fd, the power fd, the timerfd, the app wake fd, the app watch fd, the wpa command fd, and the wpa monitor fd, and a 7-slot array. `pf_frame_wait_ex` arms the timerfd, then adds each non-negative fd in that order. The monitor fd is left out when it is the command fd. `poll` uses `pf_poll_bound_ms`. When no fd was added, the function returns 0 and does not poll; the caller still `usleep`s. The dev hook is not a poll slot. The loop still caps the wait with `pf_dev_hook_poll_ms` and pumps after the wait.

`input/input.c` squares the hold's `move_px` in `int64_t` (`move_limit`). The splash hold in `platform/boot.c` passes `move_px` 100000, and that square does not fit in a 32-bit `int`. The three `pf_hold_event` sites that used `h->move_px * h->move_px` now use `move_limit`: the finger that returns after a lift, the move away from the hold origin, and the ghost-slot match. `slot_dist2` is still a 32-bit product. A distance on the panel does not cancel that hold.

`src/net/timesync.c` and `src/sources/synology.c` keep `g_stop` as `volatile sig_atomic_t` and use `__atomic_load_n` (`__ATOMIC_ACQUIRE`) and `__atomic_store_n` (`__ATOMIC_RELEASE`) for every read and write. In timesync that is `pf_timesync_test_cancel`, `svc_cancel`, `pass_once`, `sleep_ms`, `svc_main`, `pf_timesync_service_start`, and `pf_timesync_service_stop`. In synology that is `svc_cancel`, `sleep_ms`, `svc_main`, `pf_synology_service_start`, and `pf_synology_service_stop`. No other flag in those files changed to an atomic.

`pf_frame_wait_ex` is the same arm, fd order, and `poll` as main's fbdev loop. The slots, in order, are the touch service fd, the power fd, the timerfd, the app wake fd, the app watch fd, the wpa command fd, and the wpa monitor fd when it is not the command fd. The dev hook listen socket is not a poll slot on main: the loop caps the wait with `pf_dev_hook_poll_ms` and calls `pf_dev_hook_ui_pump` after the wait. The shipping loop does the same. `input/input.c` squares `move_px` in `int64_t` so the splash hold (`move_px` 100000) is defined under UBSan. Distances on the panel still do not cancel that hold.

The unit ASan/UBSan and TSan binaries link the same extra objects and `--wrap` set as `pf1007-test` (`dev_hook.o`, `fbdev_main.o`, `fbdev_lock_stubs.o`, `TMP_WRAP`), plus main's `platform/accel.c`, `platform/light.c`, and `tests/test_accel.c` through `TEST_SRCS`. Stop flags and mock listen fds use atomic accesses on main's control flow so that TSan run is defined. `https_hold`, the dial hook, and the clock/link wake stay main's. The accel reader publishes under `g_pub_mu` and keeps the device cache under `g_dev_mu`. The light sensor has no thread. The dev hook pump runs on the caller. Those three stay in the sanitizer binaries. There is no suppression file.

## Dropped

Each row is a branch part that does not land. The third column is the main commit and file that already covers it.

| Part | What was dropped | Covered by |
| --- | --- | --- |
| Wall-clock ceiling removed | `tests/test_touch_asan.c` used `CHECK(since_up >= 0)`. `docs/LATENCY.md` said the host total is printed and does not fail the run. | `e548bd9` `tests/test_touch_asan.c` (`CHECK(since_up >= 0 && since_up < 2000.0)`) and `docs/LATENCY.md` (the host total stays under 2000 ms). Both are still on `origin/main` at `9d7eef4`. |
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

`make test` builds and runs `out/bin/pf1007-frame-host` (`tests/test_frame_host.c`, `FRAME_HOST_SRCS`). The generic `out/obj/framehost` objects are compiled with `-DPF_SCREENSHOTS -DPF_TEST`, because `ui/app.h` puts the headless hooks behind `PF_TEST` or `PF_DEV_HOOK`. The temp directory is `$TMPDIR/pf1007-fh-XXXXXX` when `TMPDIR` is set and non-empty, and `/tmp/pf1007-fh-XXXXXX` otherwise. It checks link ownership (`be_wifi_drives_link() == 1`) and `02e-wifi-none` with "Wi-Fi isn't working" when the control socket is absent. When the link is down, the live check finishes as `BE_LINK_NO_WIFI` without writing the share secret. When `be_wifi_link_up()` is already 1, that block is skipped and the run prints `frame host: link is up; skipping link-down check`. That skip is not a failure.

Revert: drop `out/bin/pf1007-frame-host` from the `test` prerequisites and delete the `./out/bin/pf1007-frame-host` recipe line. Delete `FRAME_HOST_SRCS`, `FRAME_HOST_OBJS`, and the rules `out/bin/pf1007-frame-host`, `out/obj/framehost/backend/source_live.o`, `out/obj/framehost/backend/wpa_ctrl.o`, `out/obj/framehost/src/net/%.o`, `out/obj/framehost/src/sources/%.o`, and `out/obj/framehost/%.o`. Drop `$(FRAME_HOST_OBJS:.o=.d)` from the dependency include. Delete `tests/test_frame_host.c`.

### U2. `make diff` fails on a miss

`tools/visual_diff.py` `gate()` returns 1 when a screenshot directory is missing, a sheet with no reference is not listed in `tests/visual-diff-allow.txt`, any compared sheet has a raw differing-pixel count above 0 and is not in that list, or nothing was compared. The printed percentage stays `%.2f` for people. The gate does not read it. Review-only and removed sheets stay successes. `tests/check_visual_allow.sh` rejects a list that gains a name or raises its pin versus `HEAD` or versus the merge-base with `origin/main`, when the file exists there. `make test` runs `visual_diff.py --self-test` and that check. It does not run `make diff`. The 16-level compare stays main's `THRESH`.

Revert: delete `gate()` and return 0 from `main()`, drop `tests/visual-diff-allow.txt` and `tests/check_visual_allow.sh`, and drop the README sentence that says a miss fails the command.

### U3. Sanitizers on the unit binary

`make test` runs `pf1007-asan-unit` (ASan and UBSan, `detect_leaks=1`) and `pf1007-tsan` after the plain unit binary. The slideshow binary stays `detect_leaks=0`. Both unit sanitizer binaries compile `TEST_SRCS`, so they include main's accel reader, light sensor, and `tests/test_accel.c`, and they link `platform/dev_hook.c` with `-DPF_DEV_HOOK`. They also link `platform/fbdev_main.c` and `tests/fbdev_lock_stubs.c`, compiled with the same `FBDEV_TEST_CFLAGS` as `pf1007-test` (`PF_TEST`, `PF_TARGET_FRAME`) plus that binary's sanitizer flags. Those two objects are not in `make frame`.

Supporting pieces, reverted with this gate: `move_limit` in `input/input.c`; atomic `g_abort_n` / `g_abort_code` in `tests/test_main.c`; atomic `g_stop` in `src/sources/synology.c` and `src/net/timesync.c`; atomic stop, `https_hold`, and listen fds in `tests/mock_net.c`; atomic `g_now`, `g_sets`, and `g_allow_set` in `tests/test_net.c`; `g_log_mu` around the shared log in `tests/test_net.c`.

Revert: remove both binaries from the `test` prerequisites and delete their recipe lines and link rules (`out/bin/pf1007-asan-unit`, `out/bin/pf1007-tsan`, and the `out/obj/asan-unit` and `out/obj/tsan` rules, including each `platform/dev_hook.o`, `platform/fbdev_main.o`, and `tests/fbdev_lock_stubs.o` rule and their `.d` includes). Restore the `int` product in `input/input.c` and the plain stores for the abort counter, both `g_stop` flags, the mock fields, and the clock hook and log buffer in `tests/test_net.c`. Leave `platform/accel.c`, `platform/light.c`, and `platform/dev_hook.c` as main wrote them.

### U4. NEON JPEG, off the default gate

`make jpeg-neon-check` runs `tools/jpeg_neon_check.sh` and `tools/jpeg_pixels.c`. It is not a dependency of `make test`.

Revert: delete the phony target and its recipe, delete `tools/jpeg_neon_check.sh` and `tools/jpeg_pixels.c`, delete the `out/bin/pf1007-jpeg-pixels` rule, and drop the README lines for the target.

### U5. Frame wait

`platform/frame_wait.c` arms the timerfd and polls. `tests/test_main.c` `test_frame_wait` covers disarm, fd order, the monitor slot, and `SIGTERM` during the wait. `tests/test_present.c` `partial_rot_pixel` checks a 2×2 logical rect on the 270 map. The fbdev call passes touch, power, timerfd, wake, watch, wpa, and the monitor fd, with `fds` cap 7, matching the inline loop on `origin/main` at `120c4fe`.

Revert: put `poll_ms` and `arm_timerfd` back inline in `platform/fbdev_main.c` (as on `origin/main`), stop compiling `platform/frame_wait.c` (drop it from `TEST_SRCS` and `FRAME_SRCS`), delete `platform/frame_wait.c` and `platform/frame_wait.h`, delete `test_frame_wait` and `partial_rot_pixel`, and drop the `pf_frame_wait` source checks. Keep the `pf_poll_bound_ms` source check.

### U7. Parser properties

Loops beside main's hand cases: share-link code length 0..70 in `tests/test_source.c`; BSS `\xNN` bytes stepped by 17 in `tests/test_wpa.c`; EXIF orientations 1..8 plus the 0 and 9 clamp in `tests/test_task2.c`; one solid JPEG letterboxed to a known panel pixel in `test_jpeg_panel_pixel`.

Revert: delete those four blocks and their call sites. Main's hand cases stay.

## Checks

- `TMPDIR=$(mktemp -d) make test` exits 0. The plain, ASan/UBSan, and TSan unit summaries report 0 failures. Output includes `frame host ok`. `known-failing.txt` is unchanged from `origin/main`. When `TMPDIR` is set and is not `/tmp`, `tests/tmp_leak_scan.sh` lists `pf1007-*` names in that directory only. Otherwise it lists `/tmp`. `tests/test_main.c` `test_tmp_leak_scan` covers a private directory, `/tmp`, and an unset `TMPDIR`.
- `tests/test_touch_asan.c` still has `CHECK(since_up >= 0 && since_up < 2000.0)`.
- `make frame-hook-check` exits 0.
- `rm -rf out && make frame-dev` exits 0.
