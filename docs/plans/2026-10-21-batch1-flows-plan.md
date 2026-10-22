# Batch 1 flows

Spec of record: `/home/pixnbits/pfb1_spec/FLOWS.md` and `RULINGS-v6.9.md`. Do not commit those files. Update only the batch-1 sections of `docs/flows/FLOWS.md` plus the tokens the runner needs.

Wrong outcome: a flow diverges from that spec, `known-failing.txt` grows, `make frame` contains the dev hook, household data lands in the repo, or a device is touched.

## Decisions

- F06 stays as it is. Failure order is already correct. Do not edit `synology.c`, `wpa_ctrl.c`, `source_live.c`, `timepol`, or `timeset` unless a later check proves the UI cannot express the spec.
- New screens 02o, 03n, and 06z are required by F23 and F08. Borrow existing layouts (04e, 03, 06tm) under those screen ids. Do not regenerate `layout.json`. 11v stays out (F28 only).
- `pf_source_outcome_screen(BE_LINK_CLOCK)` stays `06tm`. The share UI waits on 06c for up to 30 s of sim time, then opens 06z. Self-signed outcome becomes `06t`.
- 20w and 20s stay up for the whole outage (R11). The 10 s window remains only for "Can't show some photos".
- Hook `tap X Y` is a layout point of the current orientation (1280×800 landscape, 800×1280 portrait), not a raw panel pixel. Landscape with LVGL rotation 270 stores `pf_lvgl_rot270_pixel`. Portrait uses rotation 0 and stores the point as given.
- Hook `query` reports the live overlay (`pf_app_test_live`, or `10` while the hold panel is up). `pf_app_test_screen` stays `g_screen`.
- `PF_DEV_SEED` is applied after `pf_app_init` and before `pf_app_boot_begin`.
- 06av is only the Connect result of a bad link. Keyboard Next stays on the form.
- Repo FLOWS harness wording, and only that: F23 step 6 puts `→ 03` in parentheses so the token is 03n. F25 step 8 adds `→ 05` so a copy-only cell is not stuck on 07c.
- `known-failing.txt` shrinks by F07 F08 F22 F23 F24 F25 F27. F02 stays.

## Units

1. F22: do not skip the hold panel on a same-photo redraw. Query reports live/hold.
2. F07: 06e retry calls `start_link_check`. Alt align opens 06e.
3. F08: stay on 06c while the clock is closed; 06z after 30 s; Cancel and Edit keep link and password. Runner realigns step 4 and pumps 30 s.
4. F24: self-signed → 06t. Next does not open 06av. Update the negative unit test.
5. F23: 02o and 03n via borrowed layouts and tap aliases. 04x retry rejoins the same network. NTP deny and no-DHCP are different 04x titles. End wifi is not connected.
6. F25: problem row selects 05b; pin mismatch opens 05m; last-source hold opens 05e; keep-checked hold is not factory reset.
7. F27: centre tap shows 20t to query; night touch shows 20d; 20w/20s persist. Update the window unit tests.
8. Seed before boot. Portrait tap mapping, test, and docs. `make frame-dev` byte-identical across two clean builds. `make frame` stays hook-free and reproducible. `frame-hook-check` builds what it checks.

## Tests

- `make test` with a fresh `TMPDIR` ends at 0 failures.
- Two clean `make frame` builds match. Two clean `make frame-dev` builds match. Frame binary has no dev-hook strings.
