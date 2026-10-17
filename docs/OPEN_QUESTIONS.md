# Open questions for Designer

Closest literal LVGL v9 implementations. None of the §11 single switches (R1–R4, or the light-theme off-enter switch) are turned on.

1. **Optical size.** Literata 3.103 is rendered from the static cuts in the release (`Literata72pt-Regular` for display 80 and title 56, `Literata36pt-Regular` for title-s 44), not a variable instance with `opsz` equal to the pixel size. Source Sans 3 is the static Regular / Medium / Semibold TTFs. Kerning is off (`lv_font_conv --no-kerning`).

2. **Hairlines.** 1 px and 2 px rules are filled rectangles. They are not a custom coverage mask. §11 R2 (`rule.weight=2`) is not applied.

3. **Corner masks.** Buttons, panels, keys, bars, and the preview bubble use LVGL's rounded-rectangle radius (6, 8, or pill `h/2`). They are not the spec's precomputed quarter-circle alpha masks.

4. **Icons.** Masks in `ui/icons_gen.c` are geometric A8 images generated here, recolored with `image_recolor`. They are not the design bitmaps. The wifi mark is two stacked masks (inactive arcs in `line`, active arcs in `text-2`) at a fixed level, not one two-tone mask. There is no lock glyph in `layout.json`.

5. **Hold fill.** The hold button and the settings bar are a track plus a clipped child of width `round(w * progress)`. Screenshot states use the layout's `progress` directly (0.55 draws 55%). The 0.15 jump is only in the pure hold function, not painted again on top of a screenshot state.

6. **Key preview.** The bubble is an accent rounded rect, radius 8, drawn after the hairlines. The pressed cell is the key whose centre-x matches the bubble and whose y is greatest (`key.r` under the sample bubble, not `key.4`).

7. **Keyboard behaviour that the layout does not show.** `#+=` does not open a symbol layer. Shift changes the next inserted character only; the key faces stay as laid out (lowercase). "Type a name", the settings list behind 05s Back, and the sleep-time picker are not invented screens: the click logs and stays. §6 templates are not drawn.

8. **Screen 10 photo.** The photo rect is a flat `#2C3642` fill so the panel ring can be seen. Image decode is out of scope. The two touch marks are translucent circles, not a photo of fingers.

9. **Rotation constant.** The framebuffer mapping that matches SPEC §4.2 R0 (`px = 799 - ly`, `py = lx`, touch `lx = py`, `ly = 799 - px`) is `LV_DISPLAY_ROTATION_270`, checked against `lv_draw_sw` rotate270 and `lv_display_rotate_point`. `LV_DISPLAY_ROTATION_90` matches R180 instead. LVGL's evdev calibration `v * 799 / 639` differs by at most one pixel from the spec's `tx * 800 / 640` (639 → 799 vs 798). The unit test checks the spec formula.

10. **Live two-finger hold.** The detector (3 s, 150 ms drop, 40 px) is a pure function and is unit-tested. The frame process gives `silead_ts` to LVGL's single-pointer evdev driver, so it does not also read that device for a second finger. Screen 10 is built directly for screenshots.

11. **Power key.** Short press toggles an in-process blank flag and logs. It does not write a backlight sysfs node. Long press opens screen 12. While 12 is open, a short press cancels it. Hold buttons in the simulator commit on click; the timed fill is the pure function, and screenshots use the layout progress.

12. **What the screens show.** Each screen is the `layout.json` picture for that state, including the sample copy in the spec (the strings that are in the design files). The fake backend is used for the actions (scan, connect, add, remove, preferences). Rows are not rebuilt from the backend list. Option bars stay where the layout put the selected option. Theme Day/Night recolors tokens; Auto stays night. The frame build links the fake backend. `backend_stub.c` returns `BE_NOT_IMPLEMENTED` for Wi-Fi and source changes and is compiled, not linked into `pf1007-ui`.

13. **Source Sans licence file.** The 3.052R TTF zip has no OFL text. `third_party/fonts/OFL-SourceSans3.txt` is the upstream `LICENSE.md` (SIL OFL 1.1 plus the Adobe copyright). The font name table says © 2023 Adobe, reserved font name Source.

14. **Code fonts.** `lv_font_conv` gave the hex-digit subsets a tight line box (`base_line` near 0). Labels are still placed from that font's own baseline (`label_y = at_y - (line_height - base_line)`).

15. **Accelerometer.** The frame binary always uses R0 / `LV_DISPLAY_ROTATION_270`. There is no accelerometer mapping.
