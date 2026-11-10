# Installer host screenshot tests (Step 1)

## Goal
Capture current installer LVGL (and host-only text screens) as PNGs in both panel orientations, with assertions that stay meaningful after a later redesign. Layout and copy stay as they are.

## Wrong if
Production `run_*` pixels change. Installer backup/extract/logic changes. `tests/known-failing.txt` or `tests/visual-diff-allow.txt` grow. `_test_` symbols land in `frame` / `frame-dev`. The new host binary fails `make test` (expected defects must be marked inside the test).

## Decisions
- Host binary `out/bin/pf1007-installer-screens` (LVGL + vendored body/title_s fonts + `pf_png_write_xrgb`). Not linked into `pf1007-ui`.
- R0 = 1280×800 buffer, R90 = 800×1280 buffer. Same layout coords as today (no rotation API). That is the defect evidence.
- Extract draw-only helpers that `run_*` call; loops stay in `run_*`. notnow/unavailable: host test paints existing text via the error label helper. No new production `run_*`.
- Consent production draw stays both layers on one screen. Test shoots that overlap plus isolated consent-1 / consent-2 names by hiding objects after draw.
- Expected-fail is inside the test process (exit 0). Do not grow known-failing or visual-diff-allow.

## Units
### U1. Draw seams
`src/installer/screens.c`, `screens.h` — `pf_installer_draw_error` / `draw_consent` / `draw_text`.

### U2. Host shots + assertions
`tests/test_installer_screens.c`, `Makefile` — PNG per id × {r0,r90}; checks a–d; xfail vs hard-pass printed.

### U3. Evidence
`implementation.md` under the review evidence dir: PNG paths, assertion matrix, expected-fail list.
