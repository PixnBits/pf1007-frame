# Efficiency U1 / U2

## Goal

Lock three local-work flush rows in the existing partial-mode recorder, and apply one boundary predicate to every wpa connect command, every regular file that connect writes, and captured stderr. `make test` prints `N tests, 0 failures` and exits 0. `make screenshots` exits 0.

The change is wrong if a flush budget is frozen before this table is filled, if a full-screen typing or button row is locked, if a row fails on host time, if a planted failure stays in the tree, or if frame runtime, a security file, a new runner, or a host binary is added.

## Files to touch

- `tests/test_present.c` — extend the partial-mode flush recorder with three rows.
- `tests/test_wpa.c` — the wpa mock and the one predicate. No other test file.
- `docs/HOOKS.md` — control-path rules below.
- `docs/plans/efficiency-u1u2.md` — this plan. Fill the measured-union table before any frozen rect is compiled in.

Do not modify: `src/net/tls.[ch]`, `src/net/timepol.[ch]`, `src/net/timeset_main.c`, `tools/frame/install.manifest`, `tools/frame/install-timeset.sh`, `backend/wpa_ctrl.[ch]`, `backend/share_secret.[ch]`, `backend/source_live.c`, `src/sources/synology.c`, `ui/app.c`, `ui/render.c`. Do not create `pf1007-frame-host`. Do not link `backend_fake.c` with `wifi_wpa.c`. No new third-party code, no network, no `adb` / `fastboot` / `sunxi-fel` / `qemu`, no `/dev` opens, no git writes.

## U1 rows

The recorder stays `LV_DISPLAY_RENDER_MODE_PARTIAL` on the display `tests/test_present.c` already opens. Landscape logical 1280×800, rotation 0, so flush areas and the framebuffer share one coordinate space. Each row settles the screen, clears the recorder, snapshots the framebuffer, performs one action, and records every flush until that action has presented.

The union is the bounding rect of every flush area in that window. Changed pixels are RGB bytes (the X byte is ignored) that differ from the snapshot. Host time is `CLOCK_MONOTONIC` around the action window, printed as milliseconds. It is never a failure.

| Row | Action | Fixture | Lock? |
|---|---|---|---|
| a | Type one letter | Screen `03-wifi-password`, hit `key.q` (the letter q). App clock is past the 300 ms ignore window. | Lock only when the measured union is not the full logical screen. |
| b | Tap one ordinary button that sets `g_dirty` | Screen `08-preferences`, hit `brightness[1]` (the Low option). Same screen stays up. | Same rule as (a). |
| c | One slideshow photo change | Prescale `out/test-photos/small.jpg` as `aaa` and `out/test-photos/hd.jpg` as `bbb` into a private directory. `pf_app_test_launch` with setup done, interval 3600, captions off. `pf_app_test_nav(+1)` until the rendition path changes. | May be the full logical screen. Lock the measured union. |

Failure, once a row is locked: the flush union is not contained in that row's frozen rect, or any pixel outside the union changed. A row that is not locked still prints the measurement. It does not fail on the union size.

Temp directories under `/tmp/pf1007-u1-*` are removed before `pf_test_present` returns. `make test` treats a leftover `pf1007-*` name as a failure.

### Measured unions

Filled from `DESIGN_DIR=$HOME/pf1007/design/first-boot-v6.8-full ./out/bin/pf1007-screens --match` on 2026-10-20, before any frozen rect was compiled in. That run printed `present ok`, `match 64`, and exited 0. `area_px` is `w * h`. `changed_px` is the count of RGB pixels that differ. `changed_box` is the bounding rect of those pixels. `full` is 1 when the union covers the logical screen. `g_password` already holds `home-wifi!`; row (a) still types one letter, and the masked field grows by one bullet (3 bytes). An earlier run of row (a) alone printed the same union and the same `changed_px`.

| Row | union x,y w×h | area_px | changed_px | changed_box x,y w×h | full | host_ms | locked |
|---|---|---|---|---|---|---|---|
| a key.q | 0,0 1280×800 | 1024000 | 359 | 232,138 16×48 | 1 | 1.618 | no |
| b brightness[1] | 0,0 1280×800 | 1024000 | 1674 | 710,519 186×39 | 1 | 0.613 | no |
| c slideshow nav | 0,0 1280×800 | 1024000 | 921600 | 0,40 1280×720 | 1 | 0.313 | yes |

After perf/partial-redraw (merged into this branch), measured on 2026-10-20:

| Row | union x,y w×h | area_px | changed_px | changed_box x,y w×h | full | host_ms | flushes | locked |
|---|---|---|---|---|---|---|---|---|
| a key.q | 4,138 244×310 | 75640 | 359 | 232,138 16×48 | 0 | 0.151 | 7 | yes |
| b brightness[1] | 709,481 217×96 | 20832 | 1674 | 710,519 186×39 | 0 | 0.115 | 6 | yes |
| c slideshow nav | 0,0 1280×800 | 1024000 | 921600 | 0,40 1280×720 | 1 | 0.527 | 1 | yes |

### Frozen rects

Copied from the measured union of each locked row only, after the table above is filled. An unlocked row has no frozen rect.

| Row | frozen x,y w×h | reason |
|---|---|---|
| a | 0,130 256×326 | Measured union 4,138 244×310 after perf/partial-redraw, plus an 8 px margin on each side, clipped at x=0. |
| b | 701,473 233×112 | Measured union 709,481 217×96 after perf/partial-redraw, plus an 8 px margin on each side. |
| c | 0,0 1280×800 | Measured union. A full logical flush is allowed for this row. |

## U2 predicate

One function in `tests/test_wpa.c`, called from the wpa mock on every ctrl command the connect path sends, on every regular file that connect creates or rewrites, and on stderr the connect tests capture.

`pf1007-frame-host` is not in this tree and is not created. U2 stops at `out/bin/pf1007-test`. There is no frame-host run.

Rules:

- `SET_NETWORK` `ssid` argument is lowercase hex (`[0-9a-f]+`).
- `SET_NETWORK` `psk` argument is exactly 64 hex digits, any case, and is not quoted. A raw 64-hex secret is passed through. A printable-ASCII passphrase is sent only as the PBKDF2-HMAC-SHA1 digest (4096, 32 bytes, raw SSID octets), so the `psk` argument is that digest. A quoted passphrase in the `psk` argument fails. That is the form the device supplicant rejects (`ASCII passphrase not supported`).
- `SAVE_CONFIG` as a command fails.
- The secret is the typed passphrase, when there is one, and the derived or raw 64-hex PSK, when one was sent. It may appear only as the whole `psk` argument, the whole `sae_password` argument, or the whole `psk=` value in `secrets/wifi.conf`. Anywhere else fails: other commands, the rest of `wifi.conf`, other files, the captured log, stderr.
- `secrets/wifi.conf` is mode 0600.
- A quoted `sae_password` is the allowed field for the typed passphrase. The current client quotes that argument, and `queue_network` in `backend/wpa_ctrl.c` is out of scope. The predicate does not fail that one field. A quoted passphrase in any other command, file, or stderr fails. The field name `sae_password` is not the secret: the IEEE passphrase `password` is a suffix of that name, and a hit that is only that field name does not fail.
- `wpa-reapply` is created by `touch_reapply` with mode 0644 and no payload. Requiring 0600 on it would fail the existing green connect and would require editing `backend/wpa_ctrl.c`, which this plan does not do. The predicate still reads it: the secret must not appear. Its mode is not required to be 0600. Sockets and directories are not regular credential files. The 0600 rule is `wifi.conf` and any other regular file whose contents include the secret.

Existing cases that must stay green under this predicate: raw 64-hex pass-through, the UTF-8 passphrase that is rejected before a command (`caf\xc3\xa9-pass`, `BE_BAD_INPUT`), the printable passphrase that becomes a PBKDF2 `psk` (including the IEEE KAT and the quoted-character passphrase), the `psk <redacted>` stderr capture, and the mode-0600 `wifi.conf` connect.

## docs/HOOKS.md

Update the wpa section so it states: control `psk` is always 64 hex and never a quoted passphrase; `SAVE_CONFIG` is never sent; `wifi.conf` is mode 0600. Keep the on-disk `psk=` line described as the typed passphrase, because `store_saved` still writes that and this plan does not change `backend/wpa_ctrl.c`. State that `sae_password` is the only control argument that carries the typed passphrase, and that the client quotes it.

## Stop conditions

- A locked row's flush union is not contained in its frozen rect, or a pixel outside the union changed: the row fails. Do not change `ui/app.c`, `ui/render.c`, `g_dirty`, or `pf_app_render` to make it pass.
- (Resolved) Rows (a) and (b) first measured as the full logical screen; Nick approved a separate runtime change (perf/partial-redraw, docs/plans/partial-redraw.md, PR 1). After it, both rows are local and are locked below.
- A task needs a security-file edit, a `wpa_ctrl.c` / `queue_network` edit, a new test runner, per-screen goldens, a host-time limit, a third LVGL binary, or `pf1007-frame-host`: stop that part and report it.
- U2 does not run on a frame host. Say so in the report.

## Planted-failure proof

After the rows and the predicate are green, and not left in the tree:

1. In one locked U1 row, enlarge a recorded flush past the frozen rect, or change a pixel outside the union. Run the present check. The failure message goes to `/tmp/pf1007_u1u2_plant1.log`.
2. In one U2 connect that captures stderr, print the secret on stderr. Run the unit binary. The failure message goes to `/tmp/pf1007_u1u2_plant2.log`.
3. Revert both edits. `git diff --stat` shows no planted change.

## Verification

- `make test` exits 0 and prints `N tests, 0 failures`.
- `make screenshots` exits 0.
- `git diff --stat` of the security paths above is empty.
- `git diff --stat` after the plant revert does not contain the planted lines.

Lesson for the next session: `~/.grok/lessons/pf1007-frame-u1u2/efficiency-u1u2.md`. Rows (a) and (b) stay unlocked. The field name `sae_password` is not the IEEE passphrase. `wpa-reapply` stays mode 0644.
