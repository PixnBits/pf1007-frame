# Open questions for Designer

Closest literal LVGL v9 implementations. None of the §11 single switches (R1–R4, or the light-theme off-enter switch) are turned on.

Numbers below are the original list. Resolved items stay numbered so older notes still point at the same question.

## Resolved

- **Hairlines.** 1 px and 2 px rules as filled rectangles are accepted. §11 R2 (`rule.weight=2`) stays off.
- **Corner radius.** LVGL's rounded-rectangle radius (6, 8, or pill `h/2`) is accepted in place of the precomputed quarter-circle masks.
- **Rotation.** `LV_DISPLAY_ROTATION_270` is the correct match for SPEC §4.2 R0 (`px = 799 - ly`, `py = lx`; touch `lx = py`, `ly = 799 - px`). Logical `(0,0)` lands on panel `(799,0)`. Logical `(1279,799)` lands on panel `(0,1279)`.

1. **Fractional pen.** `ui/type.c` reads the fmt_txt advance (8.4 fixed) and the kern class or pair value, adds them in 1/16 px, and rounds once at glyph placement. Drawing goes through `lv_draw_character` (the label path). `lv_draw_letter` is not used: it subtracts a rotation pivot even at angle 0. LVGL is not patched. Whole-pixel kerning is not used for screen text. Title 56 px stays on the Literata 36 pt static cut; display 80 px stays on the 72 pt cut; title-s 44 px stays on the 36 pt cut.

3. **Keyboard glyphs.** The symbols layer (screen `03-wifi-password-symbols`, and the live symbols state of screen 03) carries `[` `]` `` ` `` `|` on the same grid as the letters. Both `abc` keys return to letters. The symbols space is one cell and draws the 40 px open-box icon. Every printable ASCII 33–126 is reachable from letters, shift, or symbols. `03-wifi-password-upper` and `-caps` are night review aliases (both orientations); `make diff` skips them.

4. **OFL packaging.** The vendored texts stay pinned in `third_party/LOCK`. `make frame` copies both, byte for byte, to `out/frame/share/doc/pf1007/fonts/`. The install path is `/usr/share/doc/pf1007/fonts/`.

6. **Live two-finger hold.** While the slideshow hold is active the frame paints the §3.15 panel (surface, 2 px line, title-s label, surface-2 track, accent-2 fill). The first frame is a full redraw. Later ticks only resize the fill. Lift, a move past 40 px, or a third finger clears it. At 100% the frame opens screen 30. Screen 10 screenshots stay the layout panel on the stand-in photo.

7. **Screen 10 photo and touch marks.** Screenshots and `--screen` paste `tests/assets/stand-in-10-1280x800.png` at `(0,0)` and `stand-in-10-800x500.png` at `(0,390)`, with no JPEG round trip. The rest of the screen is black. Touch markers are not drawn on any screen. The live slideshow does not use the stand-in.

11. **DCT scale.** Designer confirmed the example. §15.1's 4000×3000 case is 3/8 for 1280×800 and 2/8 for 800×1280, which is the smallest M whose output still covers the fit. The pre-scaler follows that example. §11 R1–R4 stay off.

12. **Tap-band ring.** Designer confirmed the reference. The tap band is 10 px of background, then a top-only 2 px line, square corners. Other overlay panels stay at the 8 px ring, radius 16.

13. **room-2.** Source Sans 3 Regular at 96 px, the same character subset as `room` plus `?`. The static Regular TTF is the accepted cut. It is not a variable `opsz` instance.

15. **Rendition quality.** `pf_prescale_jpeg_quality()` returns 90. `pf1007-prescale --quality N` overrides it (clamped to 1..100). Screenshot placeholders are the lossless PNGs in `DESIGN_DIR/placeholders/fit/`, pasted 1:1; `make test` still checks the pre-scaler on its own. EXIF orientation is baked in at prescale; the sidecar records the date and the original orientation; the file has no orientation tag; the decoder does not rotate. The live photograph interior is not compared to the design PNGs. The letterbox behind a placeholder photo is black.

16. **Loading dots.** Screenshots draw the static all-three-dots accent glyph. Live screens (04, 05 Checking, 20l, 20l-bar, B1, B2) light one dot in accent and the other two in text-3. The lit dot advances left to right every 500 ms, three frames, and the first frame is the left dot. The timer invalidates that icon. The simulator uses SDL DIRECT, so the dirty rectangle stays the icon. The frame fbdev driver is `LV_DISPLAY_RENDER_MODE_FULL` with rotation 270, so that same invalidate is presented as the whole framebuffer. The render mode was not switched. The words beside those dots have no ellipsis: "Starting", "Still starting", "Loading", "Google album · checking". "Connecting…" on 04 is the title, not the dots, and it keeps the ellipsis.

20. **Evdev scale.** Designer accepts the difference of at most one pixel between LVGL's `v * 799 / 639` and the spec's `tx * 800 / 640`. The frame uses the spec map for gestures and the LVGL rotation for the pointer.

- **Screen 30 Rotation.** The row reads `Landscape` and is not a press target. The chevron stays, because the design PNG includes it. There is no accelerometer. Rows for screens 33–36 log and stay on 30; `--screen` still draws those layouts.

18. **Built-in defaults and 20e.** Three prescaled photos install at `/usr/share/pf1007/defaults` (`PF_DEFAULTS_DIR` overrides). After setup, an empty photo directory plays those photos. Live 20e opens only when setup is done and both the photo directory and the defaults directory have no renditions. `--screen 20e-no-photos-yet` still draws Designer's layout ("No photos yet", "12 of 212", the download hint). That copy is unchanged. It would be the wrong sentence while the sample photos play, and the live path does not show it then. §6's unrendered lines ("No photo sources", "Can't get photos") are not invented. A missing defaults directory counts as empty. While the defaults play, inotify on the photo directory switches over when renditions appear. There is no 1 s poll. Takeover applies the saved interval and caption mode, then waits one full interval before the next photo.

21. **Boot frame.** The first flush is B0. `lv_linux_fbdev_set_skip_unblank` is set before `set_file`, so the driver does not blank the buffer the splash filled. `pf_b0_paint` is the panel-native 800×1280 raster (eight filled bars, no anti-alias). Its XRGB bytes, with the unused byte 0, hash to `941694afb1b56b4e711f6b7cf54b02b3`. The LVGL portrait buffer, and the landscape buffer rotated 270 the way the fbdev driver does, match that raster in R, G, and B. LVGL stores `0xFF` in the unused XRGB byte. The splash and `pf_b0_paint` store `0`. The panel shows RGB. LVGL is not patched. B1 is one second after the first frame (`CLOCK_MONOTONIC`). B2 is 18 seconds of `CLOCK_BOOTTIME`. Backlight is capped at 40% until ready, then 70% on setup screens including 11, then the light stub. On a 10-step backlight the 40% cap writes level 4 and the night stub's 35% writes level 3 (`percent * max / 100`). The frame logs `pf1007: backlight request <pct>% level <n>`. Two fingers anywhere for 10 seconds (150 ms debounce; travel does not cancel; a third finger does) open screen 11, including fingers reported on the first read. The splash waits only while that hold is active, and never past 15 seconds. No error path writes text to the framebuffer.

23. **upgrade_available.** The UI reads `ui/upgrade_available` (one integer; a missing file means 0). It does not call `fw_printenv`. `ui/quick_restarts` stores `count` and `splash_ms`. The gap between splashes uses `CLOCK_REALTIME`, because `CLOCK_BOOTTIME` is 0 after each boot. A gap over 30 seconds resets the chain. The third splash inside 30 seconds opens screen 11 only when upgrade_available is 0. The chain is cleared after 30 seconds of this boot's `CLOCK_BOOTTIME`.

24. **Light after ready.** `platform/light.c` is a stub. No reading is 35% at night and 80% by day. A raw value uses the day curve (at or below 26 is 50%, at or above 60 is 100%, otherwise linear) and at night is clamped to 8–35%. The 5 second median, the EMA, and the 5 minute theme hysteresis in §10.1 are not implemented. Theme stays the prefs value. Nothing in this path opens `/sys`.

## Still open

2. **Icons.** Geometry is ported from the kit `E.icon()` path (strokes, sizes, the stroke attribute), drawn at 4× and reduced. Wi-Fi levels 0–3 come from the layout `level` (level 0 lights no arcs; wifi-off level 0 draws every arc). NAS and album icons are not generated. The ring is stroke 2, including the 80 px ring, even where a layout element records 2.5. The caps-lock shift is a filled polygon of that same outline. The symbols space icon is the 40 px open box. There is no lock glyph in `layout.json`.

3. **Second finger.** LVGL has one pointer, so a second finger does not type. Characters commit on finger-down; the preview bubble is shown while that finger is down.

5. **Hold fill on screenshots.** Remove, Reset, and Turn off require the timed hold (2 s, 3 s, 2 s) with the 15% jump at touch-down. A tap does not fire. Screenshot states still use the layout `progress` (07h draws 55%) because the screenshot path does not run a finger.

8. **What the screens show.** `--screen` is the layout picture, including the sample copy, the layout's selected option (08n is Never), and the layout pressed key and preview bubble. It does not draw touch circles. Without `--photo-dir` the 20* slides use the built-in placeholders. The interactive path (no `--screen`) shows live checkbox, word-option, and stepper state, and real renditions from `--photo-dir`, the `photo_dir` file, or `/data/photos`. "Keep downloaded photos" defaults to off. Option bars move when the live choice differs from the layout's selected index. Rows are not rebuilt from the backend list. Theme Day/Night recolors tokens; Auto stays night. The frame binary links the fake backend. Screens 33, 34, 35, and 36 are layout pictures only. The Wi-Fi scheduler is real: passive scans on 01, 02, 02e, and 36, an active scan on Scan again and once before 02e, a fresh cache shown with "Still looking for networks" until that visit's first pass ends, grey after 30 s, and a drop after 60 s only on a rebuild while no finger is down. 02e opens only after one finished passive pass and one finished active scan both saw zero networks. The live screen switches among `02-wifi-list`, `02-wifi-list-scanning`, and `02e-wifi-none`, but the rows stay the layout sample. "Looking for Wi-Fi…" is the stale-cache sentence in the spec. It has no layout element, so that state keeps the `02-wifi-list` picture. The ellipsis stays on that sentence because there are no dots beside it. Random MAC is a backend capability flag. The stub leaves it off. The fake sets it only when an active scan completes and the flag is on.

9. **Code fonts.** `lv_font_conv` gave the hex-digit subsets a tight line box (`base_line` near 0). Labels are still placed from that font's own baseline (`label_y = at_y - (line_height - base_line)`). `code`, `code_l`, and `preview` have no kern table. `preview` is ASCII 32–126.

10. **Accelerometer.** The frame binary always uses R0 / `LV_DISPLAY_ROTATION_270`. There is no accelerometer mapping. Portrait screenshots are a separate 800×1280 canvas. Screen 30's Rotation row is fixed on Landscape and is not a target. B0, B1, and B2 text on the device stays in that landscape. Portrait B1 and B2 are screenshot canvases. The day screenshot tree stores the night pixels for those three ids, because the boot palette does not follow the day theme.

14. **HEIC pipe.** `decoder_pipe.c` is the backend interface only. `open` returns -1. Nothing spawns a child. The documented pipe record is a little-endian header (`width`, `height`, `stride`) then raw RGB.

17. **Loading while the bar is up.** `20l-bar` is a layout and `--screen` draws it. v6.5 ships the reference, and `make diff` compares it. The chip is 238 px wide, from the layout. The live runner does not open that screen: with the bar up the view stays `20t-tap-controls`, and the loading chip with the bar down is `20l-loading`. The chip appears 300 ms after a decode starts, including the first photo, and the pump that commits the frame clears it in that same refresh.

19. **Native libjpeg SIMD.** The host static library is built with `WITH_SIMD=OFF` because nasm is not installed. The armhf static library is `WITH_SIMD=ON` with `-mfpu=neon -mfloat-abi=hard`. `pf1007-build:latest` has no CMake, so `make frame` builds `docker/frame.Dockerfile` (`FROM pf1007-build:latest` plus cmake) and compiles libjpeg-turbo there. The simulator image does not install libjpeg. It installs CMake and compiles the vendored tarball itself (`out/libjpeg/sim`). A host-built `libjpeg.a` can reference glibc symbols such as `__isoc23_sscanf` that Debian bookworm does not provide.

26. **Contacts already down.** After B0 the frame drains the touch fd once and feeds those edges to the splash hold, so a pair the driver reports on that read counts from the start. Whether `silead_ts` reports contacts that were already down before `open` is still unknown.
