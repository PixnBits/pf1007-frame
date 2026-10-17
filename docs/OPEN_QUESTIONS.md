# Open questions for Designer

Closest literal LVGL v9 implementations. None of the §11 single switches (R1–R4, or the light-theme off-enter switch) are turned on.

1. **Optical size.** Literata 3.103 is rendered from the static cuts in the release (`Literata72pt-Regular` for display 80 and title 56, `Literata36pt-Regular` for title-s 44), not a variable instance with `opsz` equal to the pixel size. Source Sans 3 is the static Regular / Medium / Semibold TTFs. Kerning is off (`lv_font_conv --no-kerning`).

2. **Hairlines.** 1 px and 2 px rules are filled rectangles. They are not a custom coverage mask. §11 R2 (`rule.weight=2`) is not applied.

3. **Corner masks.** Buttons, panels, keys, bars, and the preview bubble use LVGL's rounded-rectangle radius (6, 8, or pill `h/2`). They are not the spec's precomputed quarter-circle alpha masks.

4. **Icons.** Masks in `ui/icons_gen.c` are geometric A8 images generated here, recolored with `image_recolor`. They are not the design bitmaps. The wifi mark is two stacked masks (inactive arcs in `line`, active arcs in `text-2`) at a fixed level, not one two-tone mask. There is no lock glyph in `layout.json`.

5. **Hold fill.** The hold button and the settings bar are a track plus a clipped child of width `round(w * progress)`. Screenshot states use the layout's `progress` directly (0.55 draws 55%). The 0.15 jump is only in the pure hold function, not painted again on top of a screenshot state.

6. **Key preview.** The bubble is an accent rounded rect, radius 8, drawn after the hairlines. The pressed cell is the key whose centre-x matches the bubble and whose y is greatest (`key.r` under the sample bubble, not `key.4`).

7. **Keyboard behaviour that the layout does not show.** `#+=` does not open a symbol layer. Shift changes the next inserted character only; the key faces stay as laid out (lowercase). "Type a name", the settings list behind 05s Back, and the sleep-time picker are not invented screens: the click logs and stays. §6 templates are not drawn.

8. **Screen 10 photo.** Screen 10 has no placeholder, so the photo rect stays a flat `#2C3642` fill and the two touch marks stay translucent circles. Slideshow photos that name placeholder A, B, or C are JPEG renditions decoded with libjpeg-turbo. The UI does not scale the widget.

9. **Rotation constant.** The framebuffer mapping that matches SPEC §4.2 R0 (`px = 799 - ly`, `py = lx`, touch `lx = py`, `ly = 799 - px`) is `LV_DISPLAY_ROTATION_270`, checked against `lv_draw_sw` rotate270 and `lv_display_rotate_point`. `LV_DISPLAY_ROTATION_90` matches R180 instead. LVGL's evdev calibration `v * 799 / 639` differs by at most one pixel from the spec's `tx * 800 / 640` (639 → 799 vs 798). The unit test checks the spec formula.

10. **Live two-finger hold.** The frame reads `silead_ts` with a custom ABS_MT protocol B parser (up to 4 slots). The primary contact is LVGL's single pointer. The same edges feed the two-finger hold (3 s, 150 ms drop, 40 px), including a new tracking id that reappears within 150 ms and 40 px. Screen 10 screenshots are still the layout picture. The hold fill on a live slideshow is not painted; completing the hold opens settings 30.

11. **Power key.** Short press toggles blank through `backlight.h` (`bl_power` 4, brightness left as it is) and an in-process blank flag. The frame build uses the sysfs implementation (`/sys/class/backlight/backlight`, `max_brightness` read from sysfs). The simulator and the tests use the fake, or the sysfs implementation against a temp directory. Build and tests never open the real backlight node. Long press still opens screen 12. While 12 is open, a short press cancels it. Hold buttons in the simulator commit on click; screenshots use the layout progress.

12. **What the screens show.** Each screen is the `layout.json` picture for that state, including the sample copy in the spec (the strings that are in the design files). The fake backend is used for the actions (scan, connect, add, remove, preferences). Rows are not rebuilt from the backend list. Option bars stay where the layout put the selected option. Theme Day/Night recolors tokens; Auto stays night. The frame build links the fake backend. `backend_stub.c` returns `BE_NOT_IMPLEMENTED` for Wi-Fi and source changes and is compiled, not linked into `pf1007-ui`.

13. **Source Sans licence file.** The 3.052R TTF zip has no OFL text. `third_party/fonts/OFL-SourceSans3.txt` is the upstream `LICENSE.md` (SIL OFL 1.1 plus the Adobe copyright). The font name table says © 2023 Adobe, reserved font name Source.

14. **Code fonts.** `lv_font_conv` gave the hex-digit subsets a tight line box (`base_line` near 0). Labels are still placed from that font's own baseline (`label_y = at_y - (line_height - base_line)`).

15. **Accelerometer.** The frame binary always uses R0 / `LV_DISPLAY_ROTATION_270`. There is no accelerometer mapping. Portrait screenshots are a separate 800×1280 canvas.

16. **DCT scale wording.** §15.1 says the largest libjpeg-turbo DCT scale M/8 whose output is still at least the fit size. The 4000×3000 example is 3/8 for 1280×800 and 2/8 for 800×1280, which is the smallest M that still covers the fit. The pre-scaler follows the example. §11 R1–R4 stay off.

17. **Tap-band ring.** Overlay prose is an 8 px ring. The tap-band `save_under` and the reference PNGs put 10 px of background above the panel, then a top-only 2 px line, with square corners. Other overlay panels stay at the 8 px ring, radius 16.

18. **room-2.** Source Sans 3 Regular at 96 px, the same character subset as `room`. It is the static Regular TTF, not a variable `opsz` instance. Same constraint as item 1.

19. **New icons.** `pause`, `play`, `next`, `prev`, and `wifi-x` are geometric A8 masks with the layout stroke, recolored like the other icons. They are not design bitmaps. The 80 px ring uses stroke 2.5 from the layout.

20. **HEIC pipe.** `decoder_pipe.c` is the backend interface only. `open` returns -1. Nothing spawns a child. The documented pipe record is a little-endian header (`width`, `height`, `stride`) then raw RGB.

21. **Photo pixels.** Renditions are JPEG quality 90. Screenshot diffs inside the photograph will not match the design PNGs. The letterbox behind a placeholder photo is black. Chrome (bands, type, icons) is what the diff is for.

22. **Loading dots.** Screenshots draw the static dots icon. The 2 Hz animation is not painted.

23. **Loading while the bar is up.** There is no separate layout for a loading line on the bar. While the bar is up the view stays 20t. 20l is the Loading… chip with the bar down. The chip appears 300 ms after a decode starts and is cleared on the same refresh as the new photo.

24. **Settings past 32.** Screens 33, 34, 35 and Wi-Fi-inside-settings are not built. Those rows log and stay. 30, 31, and 32 are the layout pictures. Live 31 clicks update interval, shuffle, and captions in the prefs file.

25. **Native libjpeg SIMD.** The host static library is built with `WITH_SIMD=OFF` because nasm is not installed. The armhf static library is `WITH_SIMD=ON` with `-mfpu=neon -mfloat-abi=hard`. `pf1007-build:latest` has no CMake, so `make frame` builds `docker/frame.Dockerfile` (`FROM pf1007-build:latest` plus cmake) and compiles libjpeg-turbo there. The simulator image does not install libjpeg. It installs CMake and compiles the vendored tarball itself (`out/libjpeg/sim`). A host-built `libjpeg.a` can reference glibc symbols such as `__isoc23_sscanf` that Debian bookworm does not provide.
