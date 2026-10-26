# Real values on the production UI

## Goal

Every value the production renderer shows is true. Designer example strings stay in `ui/layout_gen.c` for `pf1007-screens --match` (that path leaves `text_for` NULL). Production uses `text_for()` or `hide_cb`.

A change is wrong if an example string still reaches a visible production element, if layout geometry changes, or if private lab names from NOTES are copied into the tree.

## Decisions

- Unknown fields are hidden, or show "Unknown", "Never", or "Not connected". Each choice is one line in `/tmp/uat1/choices.md`.
- `g_ssid` starts empty. The Wi-Fi password example stays, because existing tests restore it and the field shows bullets.
- Certificate screens show a real fingerprint or no code. Trust and "my helper changed it" are hidden when a code was not shown.
- Wi-Fi reapply touch failure is `BE_APPLY` (10), not a wrong password. The UI reuses `02e-wifi-none` with apply-failure copy.
- Boot link-up: a `CTRL-EVENT-CONNECTED` with no join in progress still queues `STATUS`, and `pf_wpa_pump` promotes a completed STA once `resolv.conf` is non-empty.

## Tests

- `tests/test_wpa.c`: resolv race, reapply result `BE_APPLY`.
- `tests/test_live_text.c` in the asan binary: sweep every screen's visible text through `text_for` / `hide_cb` and reject the example strings; targeted 06t, 05m, 32, sample captions, reapply screen.
- `make test` must be green. Do not push.

## Lesson

`~/.grok/lessons/pf1007-uat1/text-for-vs-layout.md` — production text is `text_for()`; layout strings are for the screenshot pin. `check_sockets.sh` treats a name ending in `bind(` as a socket bind. `wide.jpg` EXIF is July 2024; `tall.jpg` is March 2024.
