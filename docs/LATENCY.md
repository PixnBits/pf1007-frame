# Tap latency

Numbers below are either measured in this tree or labelled as estimates. This tree was not run on the frame. Device test 8 figures are from the e548bd9 binary on one core, quoted from that report. SPEC.md (first-boot v6.6) anchors are marked as such.

`PF_TRACE=1` is read once at startup. Each line is `pftrace <ms> <event> k=v` on stderr, with `CLOCK_MONOTONIC` in milliseconds and three decimals. Events: `touch_down`, `touch_up` (slot, raw and logical x/y), `gesture`, `action`, `buffer` (`HIT` or `MISS` plus decode ms), `transition_start`, `flush` (duration ms and area, and whether the present rotated), `transition_end` (ms since dispatch and since touch-up). Unset, each site is one predictable branch on `pf_trace_on`. It does not format, read the clock, or allocate. The unit test counts clock calls with the flag off.

## What the spec requires, and what the code does

SPEC §4.2 and §15: a photo change is one full present. There is no fade. With a portrait-native back buffer, that present is a memcpy of about 24 ms (measured on the frame, 2026-10-17). The same note records pfslide's rotated blit at 51 ms, a naive per-pixel rotated blit at 233 ms, and a RAM-to-RAM copy at 32 ms. A prefetched photo presents in that one frame. A photo that is not ready keeps the current frame and may show the Loading chip at 300 ms.

This tree has no multi-frame crossfade. Finger-up classifies the gesture and dispatches in the same evdev read, before `lv_timer_handler`. Dispatch then calls `lv_refr_now`, so the refresh starts in that turn. `LV_DEF_REFR_PERIOD` is 33 and no longer sits between a ready buffer and the redraw.

`LV_DISPLAY_ROTATION_270` is unchanged. Logical size stays 1280×800 in landscape and 800×1280 in portrait. Draw buffers, flush areas, and the touch pointer stay on those logical axes. Screenshots and `--screen` draw the logical canvas at rotation 0 and do not rotate. Pixels stay identical because the widget tree is the same tree as before this change.

The flush callback is `pf_present_frame`. For bare `20-slideshow` with a ready panel buffer, earlier partial strips do nothing and the last flush is `pf_present_area`: a memcpy of the whole 800×1280 panel. That buffer was built once at decode by `pf_panel_place` (contain-fit letterbox, then one tiled `pf_rotate270` for a landscape rendition, or a straight blit for portrait). A tap, a swipe, or an auto-advance does not call rotate. An orientation change drops the shown frame and may place once. `pf_present_rotate_calls` stays 0 on that path. Every other screen, including `20c-caption` and the status chips, still uses `pf_present_logical`: the same 270 map, panel `(px, py) = (799 - ly, lx)`, then a row copy. The rotate is the tiled hook in `platform/rotate270.c` (`LV_DRAW_ROTATE270_ARGB8888`). It writes the same pixels as LVGL's naive loop. Static-screen framebuffer RGB is that rotation of the logical buffer. Compare RGB only. LVGL stores `0xFF` in the unused XRGB byte. The splash and `pf_b0_paint` store `0`.

The centre zone keeps a 400 ms debounce. It does not delay the first tap. Side zones and swipes use an 80 ms same-zone bounce that drops a duplicate report (`dt > 0` and `dt < 80`). A second side tap inside 400 ms is a real step and queues under the one-step rule. Dispatch does not wait out either window.

## Host trace, prefetched tap

ASan and UBSan, `-O1`, injected evdev tap, photo already decoded. The harness flush callback does not copy and does not rotate, so `flush dur_ms=0.000` is not a render time and not a rotate time. `rotated=0` because this callback is not `pf_present_area`. The refresh that precedes the callback is what `transition_to_flush` measures.

After the same-turn refresh, the deferred prefetch, and the one-flush fix, the ASan pass in this run (captions off, prefetch HIT):

| Stage | Landscape (ms) | Portrait (ms) |
|---|---:|---:|
| finger-down to finger-up | 0.078 | 0.039 |
| finger-up to gesture | 0.011 | 0.005 |
| gesture to action | 0.007 | 0.003 |
| action to buffer HIT | 0.005 | 0.003 |
| buffer to transition start | 1.367 | 0.387 |
| transition start to flush | 1.161 | 1.161 |
| flush to transition end | 0.004 | 0.004 |
| finger-up to transition end | 2.555 | 1.563 |
| action to transition end | 2.537 | 1.555 |

Order both ways: `touch_down`, `touch_up`, `gesture kind=tap zone=next`, `action name=next`, `buffer result=HIT`, `transition_start`, one flush of the full logical screen (`rotated=0`, `dur_ms=0.000`), `transition_end`. Flushes before `transition_start`: 0. With captions on and a 5 s interval, the same prefetched change is still one full flush, and none follow for 2 s while the screen stays `20c-caption`. The caption fade is the next legal flush. The test allows this host total under 2000 ms so an ASan run does not flake. It does not claim the device is under 100 ms. The harness flush does not rotate, so these milliseconds are not a device present.

Before those two fixes the same tap emitted an extra full-screen flush on finger-down (`flushes_before_transition` 1). Landscape finger-up to end was 1.706 ms and portrait was 1.482 ms (`asan-inv.log`). That flush changed no RGB pixels. It was a layout rebuild: after any earlier two-finger cancel, `pf_hold_event` keeps returning cancel until `pf_hold_reset`, and the slideshow treated that as a dirty frame on every later finger-down.

## Pressed-zone paint, before and after

Root cause of the solid rectangle: `ui/render.c` `add_hit` set `LV_STATE_PRESSED` background opacity to cover and the colour to `press_color()`. For a photo zone that falls through to `PF_C_SURFACE_2` (night `0x002F3843`). Themes are off. `LV_USE_REFR_DEBUG` is not enabled. It is not the accent (`0x008EC3E8`). On a partial framebuffer that first flush is what the panel shows until finger-up.

ASan mid-flush RGB pixel counts while the finger was held, before the style was removed (`asan-mid.log`). The end frame was unchanged (`pixels=0`) because a second flush painted the photo back. Two flushes each hold.

| Hold | Mid-flush RGB pixels | Rect | press_ms |
|---|---:|---|---:|
| land, bar down, right | 341600 | 427×800 | 7.420 |
| land, bar down, left | 340800 | 426×800 | 7.379 |
| land, bar down, centre | 341600 | 427×800 | 7.498 |
| land, bar up, right | 238266 | 427×558 | 9.897 |
| land, bar up, left | 237708 | 426×558 | 9.888 |
| land, bar up, centre | 238266 | 427×558 | 10.123 |
| port, bar down, right | 341760 | 267×1280 | 7.431 |
| port, bar down, left | 340480 | 266×1280 | 7.579 |
| port, bar down, centre | 341760 | 267×1280 | assertion fired before the number |
| port, bar up, right | 242970 | 267×910 | 10.149 |
| port, bar up, left | 242060 | 266×910 | 10.041 |
| port, bar up, centre | 242970 | 267×910 | 10.220 |

The centre bar-down portrait line was still printing when the assertion fired; its pixel count matches the other full-height centre third.

After `lv_obj_remove_style_all` on the three zones (geometry restored, not click-focusable, not scrollable) and after the hold-cancel reset, all twelve holds report `flushes=0`, `pixels=0`, `mid_pixels=0`. Press-turn cost in the `make test` ASan pass is 0.019–0.034 ms. Nothing is flushed until the action on finger-up. A long-press release and the last finger of a two-finger hold also flush 0 when the picture did not change.

## Per-frame cost on this host, and the 816 MHz estimate

Split asked for: LVGL render, rotation, framebuffer copy.

Measured on this host, full logical frame 1280×800 XRGB8888:

- LVGL render of a prefetched slideshow swap, ASan `-O1`, the `make test` pass: 1.161 ms landscape and 1.161 ms portrait (`transition_to_flush` above). This is not a device number and it includes ASan.
- Rotation and a RAM copy, that same `make test` (`gcc -O2`, best of five, copy kept live with a volatile sink): full 1280×800 naive 0.477 ms, tiled 0.386 ms, memcpy 0.063 ms. A 427×800 zone: naive 0.127 ms, tiled 0.083 ms, memcpy 0.017 ms. The hook matched the naive pixels and `lv_draw_rotate` called it (the test fails otherwise). An earlier unloaded `--match` measured full-frame naive 0.622 ms, tiled 0.364 ms, memcpy 0.075 ms. The host memcpy is not scaled to the device by clock ratio.
- The frame binary is built `-Os`, not `-O2`. The host ratio is not an ARM `-Os` measurement.

Device anchors, not re-measured (SPEC blit note, one A33 core, 816 MHz): naive rotated blit 233 ms, pfslide rotated blit 51 ms, portrait-native framebuffer memcpy 24 ms, RAM-to-RAM copy 32 ms. Rendition JPEG decode on the device, from the task: 29–59 ms. Tap to a new photo on the device, from the task: 0.6–1.1 s. Takeover 0.70–0.84 s.

Two present costs, labelled estimate, at 816 MHz. Neither host memcpy (0.063 ms in `make test`, 0.075 ms unloaded) is scaled.

- Bare `20-slideshow`, panel buffer already oriented: SPEC's portrait-native framebuffer memcpy, about 24 ms. The 32 ms RAM-to-RAM copy is the ceiling used when the destination is ordinary RAM rather than the measured framebuffer path. This is the photo tap after the caption has ended, and any tap with captions off.
- `20c-caption` and every other screen: still one tiled rotate of the logical buffer, then a copy. Device test 8 (e548bd9, 1 core, the previous present) measured that full-frame rotate+copy at 42–50 ms when the decode worker was not competing, and 82–99 ms when it was. The fast cluster is the anchor for this path after the prefetch was moved past the present. The old host-ratio estimate, 233 × (0.364 / 0.622) ≈ 136 ms, is kept only as the naive-to-tiled proportion. It is not the number used below. Device test 8 already ran the tiled hook.

Default captions at a 5 s interval last min(8 s, interval − 2 s) = 3 s. Device test 8's taps were 1.6–2.6 s apart, so those flushes were captioned frames on the rotate path, not the bare memcpy.

## Budget, finger-up to the final frame (prefetched)

| Piece | Host, measured | Device |
|---|---|---|
| Debounce / classification wait | 0.008–0.018 ms from finger-up to action. The centre 400 ms gap and the side 80 ms bounce do not run on the first tap. | Same code path. Not re-measured. |
| Decode | HIT, 0 ms | 0 when the prefetch finished. Otherwise 29–59 ms for a rendition, and the 300 ms chip if still waiting. The next prefetch starts after the present. |
| Frames × per-frame cost | One flush. Render 1.161 ms landscape and portrait. No rotate in the harness. No second full flush for 2 s. | One full present. Bare slideshow about 24 ms (memcpy anchor). Captioned frame about 42–50 ms (device test 8, uncontended). LVGL render on device was 8.3 / 24.0 ms median/p95 and is kept. |
| Idle / timer wake | Dispatch calls `lv_refr_now` in the evdev turn. Host buffer-to-transition is 1.367 ms landscape, 0.387 ms portrait. | The old 16.6 / 32.9 ms wait was the worker taking the core before the 33 ms refresh. That wait is not on this path. |

## Candidates

| Candidate | Estimated saving | Changes the feel? | Done? |
|---|---|---|---|
| Dispatch on finger-up with no extra wait | 0 in this tree. The action is already in the evdev read. Waiting out 400 ms would have cost 400 ms; that wait is not here. | No. Shortening the 400 ms inter-tap gap would. | Already the path. |
| Drop the pressed-zone fill | Host: two flushes and 7–10 ms per press become 0 flushes. Device estimate from the host zone/full naive ratio: 233 × (0.182 / 0.623) ≈ 68 ms per flush, about 136 ms for the paint and the restore, plus the LVGL redraw of that rect (unmeasured). | No. Spec §20: the photo change is the only feedback. The rectangle was a bug. | Yes. |
| Do not rebuild the screen on a one-finger press after a consumed hold-cancel | Host: the extra full flush on finger-down is gone (`flushes_before_transition` 1 → 0). Device: up to one full present of work on every later tap. If that present was the naive blit, about 233 ms. | No. A tap is not a cancelled two-finger hold. A hold that was actually showing still redraws when it hides. | Yes. |
| Tiled 270 rotate, same pixels | Host `-O2` in `make test`: naive 0.477 ms, tiled 0.386 ms, memcpy 0.063 ms on the full frame. Still used when the present is `pf_present_logical`. | No. `memcmp` matches the naive loop. | Yes. Hooked from `lv_conf.h`. |
| Present a bare slideshow as a memcpy of the decode-time panel buffer | Spec memcpy anchor about 24 ms, against device test 8's uncontended rotate+copy of 42–50 ms. The logical draw and the screenshots do not move. | No when the panel is the same letterbox and the same 270 map. | Yes, for bare `20-slideshow`. Caption and chrome still rotate in the flush. |
| Blocked or NEON rotate beyond the 32×32 tile | Unknown. The 32 ms RAM copy is a floor for moving the frame once. | No if pixels match. | No. The tiled hook is the change that was checked. |
| Fewer fade frames, or a shorter crossfade, or skipping it | 0. The code already presents once. The spec says no fade. | Yes, if the duration or the frame count changed. | No. Designer only. |
| Partial flush | 0 on a photo change. The spec wants one full present. Partial flush is already what chips and busy-dots use. | No for the existing partial path. | Already present. |
| Kernel double buffering / page flip | Would not shrink the rotate. It would change the single wipe the spec describes for one framebuffer page. | Yes. The tear and the scan-order wipe would change. Needs the device framebuffer. | No. |
| Precomposed blend of two buffers | 0. There is no per-frame fade to skip. | Yes if it replaced the required present. | No. |
| Prefetch after the present, worker at nice 10 | Keeps a 29–59 ms decode off the present. A 5 s interval with a 60 ms decode was ready 106 ms after the present was armed, and the non-deferred path still decodes inside the interval. | No. Same photo, after the frame is up. | Yes. |
| `lv_refr_now` on dispatch | Removes the 16.6 / 32.9 ms device wait from buffer ready to transition start. Host gap is 1.367 ms landscape, 0.387 ms portrait. | No. | Yes. |
| Drop the second full flush after a prefetched change | Device test 8: an extra ~42 ms full flush, 60–130 ms after `transition_end`, on the contended taps. Host: one full flush, then none for 2 s. The invalidation was a prefetch completion that only notes the cache. | No. The caption fade still flushes. | Yes. |
| Timer wake in front of the action | 0. Not on this path. | No. | Already the path. |

## Design rules that cost time

Take these to Designer. Costs are estimates unless marked measured.

1. Opaque press fill on a zone. Not a spec rule; it contradicted §20. Before the fix: a full-height third, twice (paint and restore). Device estimate about 68 ms of naive rotate per flush. After the fix: 0 ms, measured on the host as zero flushes.
2. One full present for a photo change. Bare slideshow: about 24 ms (memcpy anchor). Captioned frame: about 42–50 ms (device test 8, uncontended rotate+copy). Both are one flush.
3. Crossfade length. Spec: no fade, one frame, about 24 ms. Code: one frame. Cost is that one present. Cutting frames would change the feel. Not done.
4. Centre 400 ms debounce, side 80 ms bounce. Cost on the first tap: 0 ms, measured (finger-up to action is under 0.01 ms on the host). The 400 ms gap drops a second centre tap. A second side tap inside 400 ms is a step. Not shortened.
5. 300 ms Loading chip. Spec, and only when the photo is not prefetched. Cost on a HIT: 0 ms. On a miss the chip is allowed at 300 ms while the current photo stays. Rendition decode is 29–59 ms, so a miss that finishes sooner never shows the chip.

## What was implemented

- Opt-in `PF_TRACE`. Off path tested by a clock-call count.
- Twelve interval steps, default 1 minute. Briefly captions are min(8 s, interval − 2 s). No auto-advance while the bar is up; every hide restarts the full interval. 20w, 20s, 20x, and 20p keep a 10 s window. 20p shows on pause, hides after 10 s while still paused, and shows again for 10 s on screen-on, a waking touch, or leaving Settings. It does not show after resume.
- The photo on screen is requested in the commit turn. Neighbour prefetch starts after the present when the frame defers it. The worker thread is nice 10.
- Zone objects carry no drawable style. A held zone does not flush. Centre debounce is 400 ms. Side bounce is 80 ms.
- A consumed two-finger cancel is reset, and a one-finger tap does not mark the frame dirty.
- Rotation 270 stays the logical display rotation. The tiled hook still serves `pf_present_logical`. A bare slideshow present does not call it.
- A prefetch that only notes the cache does not invalidate. A prefetched change is one full flush until the next caption fade.

Not implemented, because each one can change pixels or the feel, or needs the device: drawing chrome in panel coordinates, a page flip, fewer or shorter fade frames, and any write to cpufreq sysfs. Screenshot PNGs are compared with the tree saved before this run. Identity is `make test`'s `--screen` pass.

## Decode cache

`PF_PHOTO_CACHE_BUDGET` is 3 slots × 1 orientation × 2 planes × `PF_PHOTO_FRAME_BYTES` (1280×800×4 = 4096000) = 24576000 bytes. One slot is the logical rendition and the panel frame, 8192000 bytes. The shown logical buffer and its panel copy are that current slot, not a second pair. Standing pixel bytes are the budget. A landscape `pf_panel_place` still `calloc`s one logical frame (4096000) and frees it before the worker wakes the UI, so the worst case while that temporary is alive is 28672000. Both sit under `PF_PHOTO_PIXEL_MAX` (32000000). `_Static_assert` in `photo/worker.c` pins the budget, the 32 MB cap, and the place temporary. Create fails if the allocation is above the budget or the cap. `pf_show_pixel_bytes` counts the worker planes plus any show-owned copy that is not one of those planes, and `pf_show_cache_bound` fails unless that total is exactly the budget and at most the cap. The other orientation is not stored. A rotation decodes into the same planes, off the tap path. Neighbours stay prefetched in the current orientation only. Decode writes the slot in place. There is no scratch frame. `pf_worker_scratch_held` is 1 only while that decode runs. Portrait place does not allocate. Two photos make next and previous the same file, so that neighbour is stored once. Distinct neighbours each have a panel plane, in any of the three slots.

Host `make test`'s `pf1007-test` (`gcc -O2`, not ASan) `test_show_cycle_and_rss` printed VmRSS before the slideshow 16084 kB, steady 34324 kB, sampled peak 34324 kB, VmHWM 34324 kB (VmHWM before the open was already 32868 kB), after close 10848 kB. A second run of the same binary was within 100 kB on every sample, and the growth from the pre-open sample was 18240 kB both times. runN on the same test was 9756 kB before, 45220 kB steady, and 3900 kB after close. This sample sits later in the process, so the absolute before and after are higher than runN. Steady is 10896 kB under runN's 45220 kB. Growth from the pre-open sample is 18240 kB, against runN's 35464 kB. Closing the show drops 23476 kB from steady. The device slideshow on 28d4ab6, measured with the previous cache, went from 17.8 MB to 19.0–21.5 MB, peak / HWM 28.6 MB. That device figure was not re-measured here. The new standing cap is 24576000 bytes, and the place temporary keeps the worst case at 28672000.

## Decode thread affinity

The UI thread is not pinned. Pinning it would change tap latency. `pf_worker_create` records `sched_getcpu()` on the creating thread. The worker, after nice 10, calls `sched_setaffinity` only when `sysconf(_SC_NPROCESSORS_ONLN) > 1`, with every CPU except that one. One CPU is a no-op and does not call `sched_setaffinity`. If `sched_getcpu` fails or the CPU is out of range, or if `sched_setaffinity` fails, one stderr line is logged and the thread keeps running. A UI thread that later migrates can share a core. Nothing writes `/sys`. The unit hook fakes 1 CPU (no call) and 4 CPUs with the UI on CPU 2 (mask excludes 2 and includes 0, 1, and 3).

## Release with no pixel change

A one-finger press that is not a tap or a swipe does not flush. A two-finger hold that is still inside the 150 ms drop window used to return before the gesture tracker, and LVGL then clicked the zone under the last finger. A centre click opened the bar and flushed a full frame. The hold owns that contact: the lift sets the same swallow the gesture uses, and it does not mark the frame dirty. Hiding a hold panel that was actually showing is still one flush.

## Measured on 28d4ab6, and what the install should see

Device test 8 on 28d4ab6 (PF1007 Frame), prefetched taps. p95 finger-up to the frame: 1 core 140 ms; 1 core at max clock 124 ms; 4 cores 116 ms; 4 cores at max clock 76 ms. The full flush on that passing run was 42 ms and 49 ms. The miss against 100 ms is decode contention on one core plus the clock ramp, not another present. This tree does not write cpufreq. The install is 4 cores and the performance governor, on the kernel side.

Expected on that install: p95 about 76 ms, flush 42–49 ms. The present path is unchanged, and a HIT does not decode during the flush. Affinity only moves a neighbour decode off the UI CPU when more than one CPU is online, which is this install. Expected on 1 core: p95 about 140 ms (124 ms if that core is already at max clock). Affinity is a no-op there. Host memcpy is not scaled by clock. The older 55 / 76 and 34 / 58 rows above are the sum of the e548bd9 anchors, not a second measurement. The 4-core max-clock p95 of 76 ms is the number that matched the captioned estimate.

## Expected device breakdown after these fixes

Device test 8 (e548bd9, 1 core, `PF_TRACE`, 50 prefetched taps, default captions, previous present) is the before table. Stages are median / p95 in milliseconds. Finger-up to `transition_end` was 119.2 / 140.3, over the 100 ms p95 budget. The flush was bimodal: 42–50 ms on 10 back-and-forth changes, 82–99 ms on the rest, and those slow ones were followed by an extra ~42 ms full flush 60–130 ms after `transition_end`. cpufreq was schedutil. `time_in_state` was 120 MHz for 105 s, 816 MHz for 106 s, and 240–720 MHz for 136 s. The core is not pinned at 816.

| Stage | Device test 8 median / p95 | Expected median / p95 | Method |
|---|---:|---:|---|
| input to buffer HIT | 0.1 / 0.1 | 0.1 / 0.1 | Same code. Not re-measured. |
| buffer ready to transition start | 16.6 / 32.9 | 1 / 2 | The old gap was the worker's timeslice before the 33 ms refresh. `lv_refr_now` runs in the dispatch turn, and the neighbour decode waits until after the present. Host ASan gap is 0.387–1.367 ms. The 1 / 2 ms is an allowance, not a device sample. |
| transition start to first flush | 8.3 / 24.0 | 8.3 / 24.0 | LVGL render of a captioned change, kept. Bare `20-slideshow` skips the widget rebuild; that saving is not subtracted, because device test 8's taps were inside the 3 s caption. |
| full-screen flush | 89.2 / 95.0 | 45 / 50 captioned, 24 / 32 bare | Captioned: device test 8's uncontended cluster (42–50 ms), now that the decode does not share the present. Bare: SPEC memcpy 24 ms. p95 uses the 32 ms RAM-to-RAM anchor. Host memcpy is not scaled by clock. |
| finger-up to transition end | 119.2 / 140.3 | 55 / 76 captioned, 34 / 58 bare | Sum of the rows above, plus ~0.1 ms from the last flush to `transition_end` (device test 8). |

Both expected p95 figures are under 100 ms if the present runs at the clock those anchors were measured at. The second flush is gone, so it is not added after `transition_end`.

A userspace cpufreq hint was not implemented, and the kernel config is unchanged. Writing `scaling_min_freq`, or a short boost at dispatch, or spinning the core through the present, would pull a cold schedutil core up from 120 MHz toward 816 MHz. At 120 MHz a 24 ms copy is several times slower and can miss 100 ms by itself. The trade-off is power, heat, and a hint that fights schedutil after the frame is up. Device test 8 already recorded a 42–50 ms flush on this governor when the worker was not competing, so moving the prefetch past the present may be enough without a sysfs write.
