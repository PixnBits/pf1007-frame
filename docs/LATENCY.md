# Tap latency

Numbers below are either measured in this tree or labelled as estimates. The frame device was not run. Device inputs quoted from the task and from SPEC.md (first-boot v6.6) are marked as such.

`PF_TRACE=1` is read once at startup. Each line is `pftrace <ms> <event> k=v` on stderr, with `CLOCK_MONOTONIC` in milliseconds and three decimals. Events: `touch_down`, `touch_up` (slot, raw and logical x/y), `gesture`, `action`, `buffer` (`HIT` or `MISS` plus decode ms), `transition_start`, `flush` (duration ms and area, and whether the present rotated), `transition_end` (ms since dispatch and since touch-up). Unset, each site is one predictable branch on `pf_trace_on`. It does not format, read the clock, or allocate. The unit test counts clock calls with the flag off.

## What the spec requires, and what the code does

SPEC §4.2 and §15: a photo change is one full present. There is no fade. With a portrait-native back buffer, that present is a memcpy of about 24 ms (measured on the frame, 2026-10-17). The same note records pfslide's rotated blit at 51 ms, a naive per-pixel rotated blit at 233 ms, and a RAM-to-RAM copy at 32 ms. A prefetched photo presents in that one frame. A photo that is not ready keeps the current frame and may show the Loading chip at 300 ms.

This tree has no multi-frame crossfade. Finger-up classifies the gesture and dispatches in the same evdev read, before `lv_timer_handler`. A prefetched tap then rebuilds the slideshow layout once and LVGL flushes the dirty area. On the device that flush is `pf_present_area`: rotate the logical rect into a side buffer, then memcpy the rows into the framebuffer. `LV_DISPLAY_ROTATION_270` is still a software rotate. The rotate used for 270 is the tiled hook in `platform/rotate270.c` (`LV_DRAW_ROTATE270_ARGB8888`). It writes the same pixels as LVGL's naive loop. Screenshots and `--screen` draw the logical canvas and do not rotate, so the hook does not change those PNGs.

The 400 ms zone debounce drops a second zone tap. It does not delay the first. Dispatch does not wait out that window or a refresh period.

## Host trace, prefetched tap

ASan and UBSan, `-O1`, injected evdev tap, photo already decoded. The harness flush callback does not copy and does not rotate, so `flush dur_ms=0.000` is not a render time and not a rotate time. `rotated=0` because this callback is not `pf_present_area`. The refresh that precedes the callback is what `transition_to_flush` measures.

After the zone-style fix and the hold-cancel fix, the `make test` ASan pass:

| Stage | Landscape (ms) | Portrait (ms) |
|---|---:|---:|
| finger-down to finger-up | 0.044 | 0.040 |
| finger-up to gesture | 0.007 | 0.004 |
| gesture to action | 0.007 | 0.003 |
| action to buffer HIT | 0.002 | 0.002 |
| buffer to transition start | 0.483 | 0.183 |
| transition start to flush | 1.146 | 1.058 |
| flush to transition end | 0.003 | 0.003 |
| finger-up to transition end | 1.648 | 1.253 |
| action to transition end | 1.634 | 1.246 |

Order both ways: `touch_down`, `touch_up`, `gesture kind=tap zone=next`, `action name=next`, `buffer result=HIT`, `transition_start`, one flush of the full logical screen, `transition_end`. Flushes before `transition_start`: 0. The test allows this host total under 2000 ms so an ASan run does not flake. It does not claim the device is under 100 ms.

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

After `lv_obj_remove_style_all` on the three zones (geometry restored, not click-focusable, not scrollable) and after the hold-cancel reset, all twelve holds report `flushes=0`, `pixels=0`, `mid_pixels=0`. Press-turn cost is 0.016–0.024 ms. Nothing is flushed until the action on finger-up.

## Per-frame cost on this host, and the 816 MHz estimate

Split asked for: LVGL render, rotation, framebuffer copy.

Measured on this host, full logical frame 1280×800 XRGB8888:

- LVGL render of a prefetched slideshow swap, ASan `-O1`: 1.146 ms landscape and 1.058 ms portrait (`transition_to_flush` above). This is not a device number and it includes ASan.
- Rotation and a RAM copy, `make test`, `gcc -O2`, best of five, copy kept live with a volatile sink: full 1280×800 naive 0.623 ms, tiled 0.362 ms, memcpy 0.075 ms. A 427×800 zone: naive 0.182 ms, tiled 0.124 ms, memcpy 0.025 ms. The hook matched the naive pixels and `lv_draw_rotate` called it (the test fails otherwise). An earlier standalone file compiled on its own reported naive 1.277 ms and tiled 0.386 ms, and its memcpy was deleted by the compiler. Those standalone figures are not the numbers used below.
- The frame binary is built `-Os`, not `-O2`. The host ratio is not an ARM `-Os` measurement.

Device anchors, not re-measured (SPEC blit note, one A33 core, 816 MHz): naive rotated blit 233 ms, pfslide rotated blit 51 ms, portrait-native framebuffer memcpy 24 ms, RAM-to-RAM copy 32 ms. Rendition JPEG decode on the device, from the task: 29–59 ms. Tap to a new photo on the device, from the task: 0.6–1.1 s. Takeover 0.70–0.84 s.

Scaling method for the tiled rotate: multiply the device naive-blit anchor by the host tiled/naive ratio from the `-O2` bench above. 233 × (0.362 / 0.623) ≈ 135 ms. This is not an IPC model and not a clock-ratio scale. It assumes the same loop's speedup transfers, and the frame binary is `-Os` on ARM, so the ratio can move. A transpose also has a bandwidth floor near the 32 ms RAM-to-RAM copy. The present path rotates into RAM and then memcpys into the framebuffer, so a second 24 ms framebuffer write can sit on top of a RAM rotate. If the 233 ms anchor already included the framebuffer write, adding 24 ms double-counts it. The host memcpy (0.075 ms) is not scaled: this machine moves that buffer hundreds of times faster than the 32 ms device copy.

Estimate for one prefetched present on that core, after the tiled hook, labelled estimate:

- rotate about 135 ms (proportional to the `-O2` host ratio), or as low as about 32 ms if the tiled loop is bandwidth-bound
- plus up to 24 ms to store the frame in the framebuffer, if that store is separate
- plus LVGL's logical redraw, which was not measured on the device

The proportional figure is about 135–159 ms before the unmeasured redraw, against a 100 ms p95. The bandwidth-floor reading is about 32–56 ms and still excludes the redraw. Neither reading shows the device meeting 100 ms. The old naive blit alone (233 ms) already missed it. The 0.6–1.1 s device measurement is larger than one naive blit; the two host costs removed below (zone paint, and a full rebuild on finger-down) are part of that gap and are not a full accounting of it.

## Budget, finger-up to the final frame (prefetched)

| Piece | Host, measured | Device |
|---|---|---|
| Debounce / classification wait | 0.003–0.011 ms from finger-up to action. The 400 ms gap does not run. | Same code path. Not re-measured. |
| Decode | HIT, 0 ms | 0 when the prefetch finished. Otherwise 29–59 ms for a rendition, and the 300 ms chip if still waiting. |
| Frames × per-frame cost | One flush. Render 1.146 ms landscape, 1.058 ms portrait. No rotate in the harness. | One full present. Rotate estimate about 135 ms from the host `-O2` ratio, framebuffer store up to 24 ms, LVGL redraw unmeasured. |
| Idle / timer wake | Dispatch is inside the evdev read. No timer tick is required first. | Same. `LV_DEF_REFR_PERIOD` is 33 and does not sit in front of the action. |

## Candidates

| Candidate | Estimated saving | Changes the feel? | Done? |
|---|---|---|---|
| Dispatch on finger-up with no extra wait | 0 in this tree. The action is already in the evdev read. Waiting out 400 ms would have cost 400 ms; that wait is not here. | No. Shortening the 400 ms inter-tap gap would. | Already the path. |
| Drop the pressed-zone fill | Host: two flushes and 7–10 ms per press become 0 flushes. Device estimate from the host zone/full naive ratio: 233 × (0.182 / 0.623) ≈ 68 ms per flush, about 136 ms for the paint and the restore, plus the LVGL redraw of that rect (unmeasured). | No. Spec §20: the photo change is the only feedback. The rectangle was a bug. | Yes. |
| Do not rebuild the screen on a one-finger press after a consumed hold-cancel | Host: the extra full flush on finger-down is gone (`flushes_before_transition` 1 → 0). Device: up to one full present of work on every later tap. If that present was the naive blit, about 233 ms. | No. A tap is not a cancelled two-finger hold. A hold that was actually showing still redraws when it hides. | Yes. |
| Tiled 270 rotate, same pixels | Host `-O2`: 0.623 ms → 0.362 ms on the full frame (memcpy 0.075 ms, measured separately). Device estimate 233 ms → about 135 ms, saving about 98 ms against the naive blit, with the caveats above. | No. `memcmp` matches the naive loop. | Yes. Hooked from `lv_conf.h`. |
| Render panel-native (800×1280) so present is a memcpy | Spec: present becomes about 24 ms. Against a 233 ms naive blit that is about 209 ms. Against the tiled estimate it is the difference between about 135 ms and a memcpy, if the redraw cost stays. | No if the pixels match. High risk of a one-pixel drift against screenshots and `--screen`, which are logical. | No. Listed only. |
| Blocked or NEON rotate beyond the 32×32 tile | Unknown. The 32 ms RAM copy is a floor for moving the frame once. | No if pixels match. | No. The tiled hook is the change that was checked. |
| Fewer fade frames, or a shorter crossfade, or skipping it | 0. The code already presents once. The spec says no fade. | Yes, if the duration or the frame count changed. | No. Designer only. |
| Partial flush | 0 on a photo change. The spec wants one full present. Partial flush is already what chips and busy-dots use. | No for the existing partial path. | Already present. |
| Kernel double buffering / page flip | Would not shrink the rotate. It would change the single wipe the spec describes for one framebuffer page. | Yes. The tear and the scan-order wipe would change. Needs the device framebuffer. | No. |
| Precomposed blend of two buffers | 0. There is no per-frame fade to skip. | Yes if it replaced the required present. | No. |
| Prefetch in the commit turn | Removes a 29–59 ms decode from a later tap when the worker finishes inside the interval. A 5 s interval with a 60 ms decode is the test. | No. Same photo, earlier. | Yes. |
| Timer wake in front of the action | 0. Not on this path. | No. | Already the path. |

## Design rules that cost time

Take these to Designer. Costs are estimates unless marked measured.

1. Opaque press fill on a zone. Not a spec rule; it contradicted §20. Before the fix: a full-height third, twice (paint and restore). Device estimate about 68 ms of naive rotate per flush. After the fix: 0 ms, measured on the host as zero flushes.
2. One full present for a photo change. Spec, about 24 ms if the buffer is already panel-native. This tree still software-rotates. Remaining device estimate about 135 ms rotate plus up to 24 ms framebuffer store, plus an unmeasured LVGL redraw. This is the rule most likely to miss a 100 ms p95.
3. Crossfade length. Spec: no fade, one frame, about 24 ms. Code: one frame. Cost is that one present. Cutting frames would change the feel. Not done.
4. 400 ms zone-tap debounce. Spec. Cost on the first tap: 0 ms, measured (finger-up to action is under 0.02 ms on the host). It drops a second zone tap inside the window. Not shortened.
5. 300 ms Loading chip. Spec, and only when the photo is not prefetched. Cost on a HIT: 0 ms. On a miss the chip is allowed at 300 ms while the current photo stays. Rendition decode is 29–59 ms, so a miss that finishes sooner never shows the chip.

## What was implemented

- Opt-in `PF_TRACE`. Off path tested by a clock-call count.
- Twelve interval steps, default 1 minute. Briefly captions are min(8 s, interval − 2 s). No auto-advance while the bar is up; every hide restarts the full interval. 20w, 20s, and 20x keep their 10 s windows across a photo change. 20p stays a pause mode. Prefetch starts in the commit turn.
- Zone objects carry no drawable style. A held zone does not flush.
- A consumed two-finger cancel is reset, and a one-finger tap does not mark the frame dirty.
- Rotation 270 goes through the tiled hook. Pixels match the naive loop.

Not implemented, because each one can change pixels or the feel, or needs the device: panel-native drawing, a page flip, fewer or shorter fade frames. Screenshot PNGs are compared with the tree saved before this run. Identity is `make test`'s `--screen` pass.
