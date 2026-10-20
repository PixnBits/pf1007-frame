# Partial redraw for local UI updates

## Goal

A text, value, or press-state change on the screen that is already up must invalidate and flush only the widgets that changed. A screen change (`go()`), rotation, theme or day-night switch, and a slideshow photo change may still flush the whole logical screen.

Wrong if any settled pixel, click, or screen-navigation behaviour changes. `make screenshots` PNGs must stay byte-identical to the capture taken before this change. Existing present tests stay as they are (no U1 rows on this branch).

## Why a local edit flushes 1280x800

`g_dirty` means "rebuild". `present_now` and `pf_app_idle` call `pf_app_render`, which calls `pf_render_layout`. That loads a new LVGL screen. `lv_screen_load` invalidates the whole 1280x800 logical screen, then `lv_refr_now` flushes it.

The press fill is already local. `add_hit` paints `LV_STATE_PRESSED` on the hit object, and LVGL invalidates that object only. The full-screen flushes are the idle rebuilds after the press and the release, not the press fill.

Measured on the pre-change binary (headless, `LV_DISPLAY_RENDER_MODE_PARTIAL`, 1280x800). Union is every flush in the gesture. `changed_box` is the settled framebuffer against the frame before the gesture.

### Before: key.q on 03-wifi-password

Password starts as `home-wifi!`. The tap commits `q` (field string grows by 3 bytes, one bullet).

Flushes:

- `20,344 124x104` — key.q press fill
- `0,0 1280x800` — rebuild while the finger is still down (new bullet, caret, preview)
- `0,0 1280x800` — rebuild after release (preview removed)

`probe a-key.q union 0,0 1280x800 area_px 1024000 changed_px 359 changed_box 232,138 16x48 outside 0 full 1 flushes 3 overflow 0`

### Before: brightness[1] on 08-preferences

Flushes:

- `806,481 120x96` — press fill
- `806,481 120x96` — release (the click sets `g_dirty` but does not rebuild inside that flush)
- `0,0 1280x800` — idle rebuild of the option labels and the selection bar

`probe b-brightness[1] union 0,0 1280x800 area_px 1024000 changed_px 1674 changed_box 710,519 186x39 outside 0 full 1 flushes 3 overflow 0`

## Decision

Keep one `g_dirty` path. After `pf_app_render` has filled `pf_render_opts_t` and chosen the layout, try an in-place patch. If the patch cannot prove the chrome is unchanged, call `pf_render_layout` as today.

The patch runs only when the live screen was built by `pf_render_layout` and a structural signature matches. The signature covers everything that changes which objects exist or how chrome is painted: layout pointer and size, night (B-screens stay night), `draw_touch`, hide, icon id/level/color, checkbox, `action_off`, hold permille and hold-panel geometry, `hit_off`, progress, symbols/shift/review/live keys/caret/dots/pause, Wi-Fi marks, and the wide-space press rect.

The signature does not cover the strings from `text_for`, `text_color`, `option_on` (label style and selection bar), the caret x, or the live key preview. Those are the patch. `photo_for` set means slideshow: the patch refuses, so a photo change stays a full flush. `go()`, rotation (a different layout), and theme/night fail the signature and take the full path.

On a match, with invalidation off: delete and redraw changed text through the same `draw_text` path, `lv_obj_move_to_index` back to the old child index, hide or show an existing option bar, create or delete the synthetic selection bar the layout already draws after the labels, move the caret, and replace the live preview. Then `lv_obj_update_layout`, turn invalidation on, `lv_obj_invalidate_area` on the screen for each old and new box, and `lv_refr_now`. Hit objects stay, so `LV_STATE_PRESSED` still invalidates only that control.

Refuse, before mutating, when the field would ellipsize, a new string would not fit the type-job arena (`pf_type_can_add`), a text or layout bar would have to be created that this screen never tracked, or the invalidate list would exceed 48 areas. The caller then does the normal full rebuild. `pf_type_begin` stays on that full rebuild only. A patch must not reset the arena: live text objects still hold job indexes.

Clear the patch bookkeeping when the tree or the arena no longer matches the slots: start of `pf_render_layout`, `pf_render_blank`, and the `pf_render_room_chip` path that calls `pf_type_begin`.

Press fills in `add_hit` stay as they are. The measured press flushes are already the widget.

Mid-hold difference, accepted: today's rebuild drops `LV_STATE_PRESSED` until the next indev read, so the key fill disappears while the finger is down. Keeping the same hit object keeps the fill until release. The settled frame, after release, must match the pre-change framebuffer. Screenshots never include a live press.

## Files

- `ui/app.c` — `pf_app_render` tries the patch, then the full layout. Splash, pin, blank, slideshow photo, and room-chip early paths stay.
- `ui/render.h`, `ui/render.c` — record text, bar, caret, and preview while laying out; patch them in place. Layout paint order, colours, and geometry stay.
- `ui/type.h`, `ui/type.c` — `pf_type_can_add` so a patch can refuse before `queue` asserts.

No present-test edits. No security files. No probe left in the tree.

## Screenshot identity

Screenshots and `--match` call `pf_render_layout` directly. The patch is not on that path. Recording pointers during layout does not add objects or change draw order. The first present of a screen is still one full-screen flush, because `lv_screen_load` still invalidates the screen the present tests build with `pf_render_layout`.

## Risks

- A new text object appended at the end paints above later siblings. Move it back to the deleted child's index, or refuse and rebuild.
- `set_pos` / `set_width` with invalidation on marks layout dirty and the refresh can dirty a much larger box. Mutate with invalidation off, settle layout, then invalidate the old and new areas only. Same rule as the room chip and the hold fill.
- Orphaned type jobs accumulate until the arena is tight, then one full rebuild resets it. Do not call `pf_type_begin` while tracked objects are still on screen.
- A signature miss on key.q or brightness[1] shows up as a full-screen union. A signature hit that skips a chrome change shows up as a framebuffer mismatch against the dumps saved before the change.
- Hiding a layout bar must match not drawing it. The bar is a solid rect; a hidden object does not paint.

## Test plan

- Rebuild and rerun the `/tmp` probe. Record the after union, flush count, and changed box for key.q and brightness[1] in this file. Settled framebuffers must match the pre-change dumps. Leave no probe source in the repo.
- `make screenshots`, then byte-compare every PNG under `out/screens` and `out/screens-day` with the pre-change copy. Expect 0 differences.
- `make test` must still print `match 64` and `N tests, 0 failures`. Present tests are unchanged.
- `rm -rf out && make frame` twice. `sha256` of `out/frame/pf1007-ui` and `out/frame/lib/pf1007/pf1007-timeset` matches across the two builds.

## After

Same probe, after the patch. Settled framebuffers match the pre-change dumps byte for byte (`cmp` of both 4096000-byte buffers). `changed_box` is unchanged. `full` is 0.

### After: key.q on 03-wifi-password

Flushes:

- `20,344 124x104` — key press fill
- `97,158 146x13` — previous field glyphs
- `232,138 3x48` — caret, old x
- `245,138 3x48` — caret, new x
- `4,220 156x120` — preview while held
- `20,344 124x104` — key release
- `4,220 156x120` — preview removed

`probe a-key.q union 4,138 244x310 area_px 75640 changed_px 359 changed_box 232,138 16x48 outside 0 full 0 flushes 7 overflow 0`

The union is the key, the preview above it, and the field/caret. It is not 1280x800.

### After: brightness[1] on 08-preferences

Flushes:

- `806,481 120x96` — press fill
- `806,481 120x96` — release
- `709,518 69x24` — brightness[0] label
- `837,518 59x24` — brightness[1] label
- `712,555 68x3` — layout bar hidden
- `837,555 59x3` — synthetic bar for the live selection

`probe b-brightness[1] union 709,481 217x96 area_px 20832 changed_px 1674 changed_box 710,519 186x39 outside 0 full 0 flushes 6 overflow 0`

The union is the hit plus the two labels and the two bar rects.

| Gesture | Before union | After union | changed_box |
|---|---|---|---|
| key.q | `0,0 1280x800` (3 flushes, full) | `4,138 244x310` (7 flushes) | `232,138 16x48` both |
| brightness[1] | `0,0 1280x800` (3 flushes, full) | `709,481 217x96` (6 flushes) | `710,519 186x39` both |
