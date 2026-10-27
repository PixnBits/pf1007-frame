# Hold panel and one pager row

## Goal

Portrait two-finger Settings hold stays fully on the logical canvas. A paged Wi-Fi list draws one pager row (one prev, the count, one next) in both orientations.

A change is wrong if it special-cases one screen id, clips text or controls, adds a pager to portrait Settings (screen 30), or moves Settings off the rotation preference onto the slideshow panel flag.

## Decisions

- Hold placement is SPEC §3.15, not a new choice. `pf_hold_panel_x/y` already match it. Callers pass the logical canvas (1280×800 landscape, 800×1280 portrait), including the splash hold geom.
- Wi-Fi lists (`02`, `02-scanning`, `02-looking`, `36`) use the portrait layout when the logical canvas is portrait (`g_portrait`). `30` and `34` stay on `g_orient_r90`. Portrait `30` has no pager.
- Rows per page are the `net[N]` slots in the layout being shown (4/6 for the list, 3/5 for scanning). `wifi_pages`, `row_at`, and mark synthesis share that count. On a size change, `page = first_visible / rows_per_page`.
- `fill_wifi_marks` only synthesizes slots that exist on that layout. Extra pitched chevrons are what stacked the landscape pager.
- Screen `37` borrows the list layout but is not a live Wi-Fi list. It stays on the landscape borrow.

## Tests

- Asan, both orientations: hold title, panel, and 8 px ring on-screen for both contact halves; title inside the §2.1 content column.
- Wi-Fi list at 16 placeholder nets (`pf1007-lab`, `netA`…) and at one net; scanning list; looking (no pager); `36`; `30` landscape (one pager row) and portrait with the rotation preference (no pager).
- Fail when any text ink or control rect leaves the logical screen, when list/pager text leaves the content column, or when a multi-page pager is not exactly one prev, one count, and one next on one row. One page: those three disabled, or absent.

Lesson for the next session: ~/.grok/lessons/pf1007-ui-layout/hold-and-pager.md
