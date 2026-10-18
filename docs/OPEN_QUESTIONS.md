# Open questions for Designer

Closest literal LVGL v9 implementations. None of the §11 single switches (R1–R4, or the light-theme off-enter switch) are turned on.

## Resolved

- **Hairlines.** 1 px and 2 px rules as filled rectangles are accepted. §11 R2 (`rule.weight=2`) stays off.
- **Corner radius.** LVGL's rounded-rectangle radius (6, 8, or pill `h/2`) is accepted in place of the precomputed quarter-circle masks.
- **Rotation.** `LV_DISPLAY_ROTATION_270` is the correct match for SPEC §4.2 R0 (`px = 799 - ly`, `py = lx`; touch `lx = py`, `ly = 799 - px`). Logical `(0,0)` lands on panel `(799,0)`. Logical `(1279,799)` lands on panel `(0,1279)`.

## Still open

1. **Fractional pen.** Kerning is on. Title 56 px uses the Literata 36 pt static cut; display 80 px stays on the 72 pt cut; title-s 44 px stays on the 36 pt cut. SPEC §2.3 also says to keep fractional positions until the final glyph. LVGL's fmt_txt font rounds each glyph advance after kerning (`(adv_w + kv + 8) >> 4`). That is the closest literal. A custom shaper is not in this tree.

2. **Icons.** Geometry is ported from the kit `E.icon()` path (strokes, sizes, the stroke attribute), drawn at 4× and reduced. Wi-Fi levels 0–3 come from the layout `level` (level 0 lights no arcs; wifi-off level 0 draws every arc). NAS and album icons are not generated. The ring is stroke 2, including the 80 px ring, even where a layout element records 2.5. The caps-lock shift is a filled polygon of that same outline; `ed.py` does not draw a separate filled shift. There is no lock glyph in `layout.json`.

3. **Keyboard glyphs LVGL cannot show from this layout.** The faces are the digit row, `a–z` / `A–Z`, space, `.` `-`, and the `#+=` map `!@#$%^&*()_+=/\?:;'",<>{}~`. These ASCII characters are not on any key, so they are not invented: `[` `]` `` ` `` `|`. LVGL has one pointer, so a second finger does not type. Characters commit on finger-down; the preview bubble is shown while that finger is down.

4. **OFL packaging.** The vendored texts are pinned in `third_party/LOCK` (`OFL-Literata.txt`, `OFL-SourceSans3.txt`). The 3.052R zip has no licence file. Upstream `LICENSE.md` at that tag hashes to `89ad2c4f66dd29127527493e729c31e731f111cf10faf5774c3db9275ed0c22c`, which is not the vendored file, so the vendored text was not replaced. The frame image does not install either file to `/usr/share/doc/pf1007/fonts/`. Spec wants both texts there. The Dockerfile only adds CMake and builds the static binary.

5. **Hold fill on screenshots.** Remove, Reset, and Turn off require the timed hold (2 s, 3 s, 2 s) with the 15% jump at touch-down. A tap does not fire. Screenshot states still use the layout `progress` (07h draws 55%) because the screenshot path does not run a finger.

6. **Live two-finger hold.** The frame reads `silead_ts` (up to 4 slots) and the two-finger hold (3 s, 150 ms drop, 40 px) opens settings 30. The hold fill is not painted on a live slideshow. Screen 10 screenshots stay the layout picture. The primary contact is LVGL's single pointer.

7. **Screen 10 photo.** Screen 10 has no placeholder, so the photo rect stays a flat `#2C3642` fill and the touch marks stay circles. Touch marks are drawn by the screenshot renderer and by `--screen`, which uses that same picture. The live simulator and the frame, with no `--screen`, still do not draw them.

8. **What the screens show.** `--screen` is the layout picture, including the sample copy, the layout's selected option (08n is Never), the layout pressed key and preview bubble, and touch circles. Without `--photo-dir` the 20* slides use the built-in placeholders. The interactive path (no `--screen`) shows live checkbox, word-option, and stepper state, and real renditions from `--photo-dir`, the `photo_dir` file, or `/data/photos`. "Keep downloaded photos" defaults to off. Option bars move when the live choice differs from the layout's selected index. Rows are not rebuilt from the backend list. Theme Day/Night recolors tokens; Auto stays night. The frame binary links the fake backend.

9. **Code fonts.** `lv_font_conv` gave the hex-digit subsets a tight line box (`base_line` near 0). Labels are still placed from that font's own baseline (`label_y = at_y - (line_height - base_line)`).

10. **Accelerometer.** The frame binary always uses R0 / `LV_DISPLAY_ROTATION_270`. There is no accelerometer mapping. Portrait screenshots are a separate 800×1280 canvas.

11. **DCT scale wording.** §15.1 says the largest libjpeg-turbo DCT scale M/8 whose output is still at least the fit size. The 4000×3000 example is 3/8 for 1280×800 and 2/8 for 800×1280, which is the smallest M that still covers the fit. The pre-scaler follows the example. §11 R1–R4 stay off.

12. **Tap-band ring.** Overlay prose is an 8 px ring. The tap-band `save_under` and the reference PNGs put 10 px of background above the panel, then a top-only 2 px line, with square corners. Other overlay panels stay at the 8 px ring, radius 16.

13. **room-2.** Source Sans 3 Regular at 96 px, the same character subset as `room`. It is the static Regular TTF, not a variable `opsz` instance.

14. **HEIC pipe.** `decoder_pipe.c` is the backend interface only. `open` returns -1. Nothing spawns a child. The documented pipe record is a little-endian header (`width`, `height`, `stride`) then raw RGB.

15. **Photo pixels.** Renditions are JPEG quality 85. EXIF orientation is baked into the pixels at prescale; the sidecar records the date and the original orientation; the file has no orientation tag; the decoder does not rotate. Screenshot diffs inside the photograph will not match the design PNGs. The letterbox behind a placeholder photo is black.

16. **Loading dots.** Screenshots draw the static dots icon. The 2 Hz animation is not painted.

17. **Loading while the bar is up.** There is no separate layout for a loading line on the bar. While the bar is up the view stays 20t. 20l is the Loading… chip with the bar down. The slideshow runner shows that chip 300 ms after a decode starts, including the first photo, and the pump that commits the frame clears the chip in that same refresh.

18. **Settings past 32.** Screens 33, 34, 35 and Wi-Fi-inside-settings are not built. Those rows log and stay. 30, 31, and 32 are the layout pictures. Live 31 uses the spec stepper (10 s through 1 day), not ±15 s.

19. **Native libjpeg SIMD.** The host static library is built with `WITH_SIMD=OFF` because nasm is not installed. The armhf static library is `WITH_SIMD=ON` with `-mfpu=neon -mfloat-abi=hard`. `pf1007-build:latest` has no CMake, so `make frame` builds `docker/frame.Dockerfile` (`FROM pf1007-build:latest` plus cmake) and compiles libjpeg-turbo there. The simulator image does not install libjpeg. It installs CMake and compiles the vendored tarball itself (`out/libjpeg/sim`). A host-built `libjpeg.a` can reference glibc symbols such as `__isoc23_sscanf` that Debian bookworm does not provide.

20. **Evdev scale.** LVGL's calibration `v * 799 / 639` differs by at most one pixel from the spec's `tx * 800 / 640` (639 → 799 vs 798). The frame uses the spec map for gestures and the LVGL rotation for the pointer.
