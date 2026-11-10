# Installer screens redesign

Landscape only, 1280×800, rotation 270. Day palette. Presentation changes plus the progress hook and the QR format-bit fix.

## Decisions

- Drop portrait layouts and r90 screenshot cases.
- "Install now?" replaces the 3 s hold. Yes stays locked 1000 ms, then needs a new click. Install is never focused.
- On-screen copy comes from the design strings. `pf_installer_*_text()` and `--dump` stay byte-stable.
- Extract step time is "About 15 min". Pass 1 stays about 20 min, pass 2 about 50 min.
- `--progress STEP` paints once and exits. `pf_progress` shows pass1/pass2. space, verify, and extract call the same helper. No other install-script behavior changes.
- `--done` shows the power-off-and-remove-card copy.
- `targets/install.sh` question and risk match the design. QR `place_format` matches the proposed patch.
- Buttons are `lv_obj` (LVGL button widget is off). The QR is one image, not a canvas.

## Files

- `src/installer/screens.c`, `screens_copy.c`, `screens.h`, `main.c`, `qr.c`
- `ui` fonts, icons, and theme are linked, not edited
- `image/installer/lib/common.sh`, `pf-firstboot.sh`, `targets/install.sh`
- `tests/test_installer_screens.c`, `tests/installer/test_qr.c`, `tests/installer/test_progress_ui.sh`
- `Makefile` link lists and the new shell test

## Tests

- 15 landscape shots, hard-pass on one-screen, no-tags, bounds, install-focus
- QR test decodes the install URL and checks format bits computed in the test
- Progress test: space, pass1, pass2, verify, extract each call the UI; notnow and install exit codes stay the same
- Do not grow `known-failing.txt` or `visual-diff-allow.txt`

## Out of scope

Portrait, night palette, backup/extract/resume logic, pushing.
