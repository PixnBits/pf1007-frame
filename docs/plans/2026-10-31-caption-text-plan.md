# Caption text

## Goal

When Settings > Slideshow > Captions is Briefly or Always, the slideshow caption box draws the album and the month-year. Off leaves the photo with no box. Day and Night, and both slideshow rotations (landscape present at 270, portrait present at 0).

## Wrong if

- Briefly or Always hides a box that has a real album or a parseable date.
- Off, or a photo with nothing to say, paints a box.
- A theme or a rotation clips the glyphs or paints them in the box fill.
- A test only checks the box fill, or only checks the layout strings "Lake Tahoe" / "July 2024".

## Root cause

Traced from the sidecar through `pf_slide_view` to `draw_room_chip`.

`caption_text()` is true when the raw album or the raw `when` is non-empty. That selects `20c-caption` for Briefly (inside the window) and Always. `caption_text_for` then returns `""` for an album of `synology` or empty, and for a `when` that `pf_exif_month_year` rejects. The parser accepts only `YYYY:MM:DD`. `2024-03-15` fails.

`draw_fitted_chip` copies each live line, skips `""`, and returns 0 when no line remains. `draw_room_chip` then paints the design panel and calls `draw_text` with that same empty override, so the layout strings are not drawn either. Pixels: a full design-sized surface bar, zero glyphs. Seen for album `synology` with the date cleared, and for an empty album with `2024-03-15`.

A visible album plus a colon-form date does draw. Headless canvases on the device path (display created at 800×1280, then rotation 270 or 0) show "North Room" and "March 2024" in Day and Night, landscape and portrait, including rotation 180. The room font, `PF_C_TEXT` against `PF_C_SURFACE`, and the fitted chip are not the miss. Screenshot sheets of `20c-caption` already contain the layout glyphs, because `text_for` is NULL there and the design panel is the intended paint.

## Decisions

- `pf_exif_month_year` accepts `:` or `-` between year, month, and day. An ISO date becomes "March 2024" and the fitted chip draws it. The box stays.
- The caption view counts only a line the UI will draw. The literal album `synology` does not count. A `when` that still does not parse does not count. Off, and a photo with no line, stay on `20-slideshow` with no box.
- If a live `20c-caption` still has no line, do not fall through to the design panel. Screenshots keep `text_for` NULL and keep the design panel and the layout strings.
- No change to box visibility for a real album or a parseable date. No placeholder text.

## Files

- `photo/exif.c` — date separators.
- `photo/slide.c` — caption view follows drawable lines.
- `ui/render.c` — no design panel when live caption lines are empty.
- `ui/app.c`, `ui/app.h` — test hook to select Day or Night. `pf_app_test_launch` does not apply `prefs.theme` to `g_night`.
- `platform/headless.c` — pixel test on the screenshot render path.
- `tests/test_task2.c` — month-year and view checks.

## Tests

- Slideshow, headless, device-sized canvas. Captions 0, 1, and 2, Day and Night, landscape rotation 270 and portrait rotation 0.
- Inside the layout caption rect, glyphs are pixels that differ from the surface fill by more than 24 and sit within 40 of `PF_C_TEXT`. Count above 2000 when the box is shown.
- Off, and a hidden album with no date, assert the screen is not `20c-caption` and the rect is not a surface fill.
- An empty album with `2024-03-15` asserts those glyph pixels.
- `20c-caption.png` is already in both sizes and both themes. `tools/visual_diff.py` does not skip it. Sheets paint layout strings, so they do not catch a live-only miss. Screenshot pixels stay the same. No reference or review sheet is updated.

## Out of scope

Device present, framebuffer, serial, and block devices. Mainline init, `mkrd-blind.sh`, `third_party`. Design PNGs under `<design-dir>`.
