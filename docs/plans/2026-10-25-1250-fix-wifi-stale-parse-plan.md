# TEMP-DISABLED field order and stale 4-way window

## Goal

A wrong key during connect still becomes `BE_WRONG_PASSWORD`. A TEMP-DISABLED line is stale only from fields after the quoted SSID, or from a plain SSID that is clearly a different network.

## Wrong if

- `auth_failures` or `reason` is read from inside the SSID value.
- A second `WPA: 4-Way Handshake failed` line moves `hs_deadline`.
- The 4-way phrase matches anywhere except the start of the line after the `<N>` prefix.
- `auth_failures=2x` counts as 2.
- An SSID mismatch is treated as a different network when the quoted text has a backslash escape, a decoded byte outside printable ASCII, or the SSID being joined has a non-printable byte, `\`, or `"`.
- `unit\x2dtest-ssid` that decodes equal to the attempt stops failing on `auth_failures=1`.
- Frame control flow changes beyond these rules. No new third-party code.

## Decisions

- One parser fills ssid bytes/len/ok, escape and non-printable flags, auth_failures presence/value, reason pointer/len, and an ambiguous flag.
- Order is the event name, ` id=<digits>`, ` ssid="..."`, then only the text after the closing quote.
- A `"` after that quote, or any break in that order, is ambiguous: not stale, and the attempt fails as a wrong password.
- A trusted mismatch or `auth_failures >= 2` is stale. An untrusted mismatch uses only the auth_failures rule.
- `reason=WRONG_KEY` or a reason token starting with `AUTH` is the wrong-password sentence. Another parsed reason stays `BE_ERR`.
- `hs_pending` and `hs_deadline` are set only when nothing is already pending.
- ASan coverage is a small `tests/fuzz_wpa.c` plus a `PF_TEST` event hook. Skip it only if the asan link needs a large Makefile change or clashes with `backend_fake.c`.

## Tests

- SSID `unit auth_failures=2 x` with post-ssid `auth_failures=1` and `reason=WRONG_KEY` is `BE_WRONG_PASSWORD` immediately and after a held 4-way.
- After a wrong attempt, a 4-way at `t` and another at `t+1500` still fails at `t+2000`.
- `4-Way Handshake failed` inside another event's `ssid="..."` does not fail the attempt as a handshake.
- `auth_failures=2x` does not count as 2. A bare `auth_failures=2` at end of string still does.
- Joining `unit-caf` plus a non-ASCII byte, with a TEMP-DISABLED text that does not decode equal and `auth_failures=1`, is `BE_WRONG_PASSWORD`.
- Existing stale-key cases, including the equal `\x2d` SSID, stay as they are.

## Files

- `backend/wpa_ctrl.c`, `backend/wpa_ctrl.h`
- `tests/test_wpa.c`, `tests/fuzz_wpa.c`, `tests/test_sec.c`, `tests/corpus/wpa/`
- `Makefile` only for the fuzz object and the asan link
