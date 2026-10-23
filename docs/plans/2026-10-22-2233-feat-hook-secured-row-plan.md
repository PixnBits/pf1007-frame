# Dev hook secured row, query wifi, hookc

Branch `feat/hook-secured-row` from `89862a2`. Local commits only. No push.

Wrong outcome: hook code in the frame binary or the install manifest, `fault wifi secured` clearing `joined` or the reverse, an invalid SSID changing either, the secured row hidden or not tappable, `query` changing non-list screens, a password on a command line or in a hook log, or edits to tls, timepol, timeset, `backend/wpa_ctrl.c`, secrets, `source_live.c`, `synology.c`, or `tests/flows/known-failing.txt`.

## Decisions

- `PF_DEV_WIFI_SECURED = 9` plus `g_secured_ssid[33]`. `joined_ssid_ok` validates both. Invalid input returns before any write.
- `arm_wifi` (down, radio, empty, open, hidden, no_dhcp, no_ntp) still clears joined and also clears secured. `arm_wifi_secured` does not clear joined. `arm_wifi_joined` does not clear secured, and leaves the enum at `SECURED` when that row is armed. Otherwise joined still sets `JOINED`.
- `pf_dev_fault_wifi_joined` is true when the joined SSID is set, including while the enum is `SECURED`. `wifi_wpa.c` status and link-up call that getter. `fault wifi connect` stays independent.
- Scan replacement: a secured SSID is one visible WPA2 row (`hidden` 0, `sec` WPA2, dbm -50). Empty, open, and hidden are unchanged.
- Exactly one list row is applied in `ui/app.c` `wifi_rows_load` under `PF_DEV_HOOK`, not in `wifi_sched.c`. The flow binary compiles `wifi_sched.c` without `PF_DEV_HOOK`. The filter keeps or synthesizes that SSID and clamps the page. A matching joined SSID can still show Connected and is not forced tappable.
- `query` adds `wifi` only on `02-wifi-list`, `02-wifi-list-scanning`, `02-wifi-list-looking`, and `36-settings-wifi`. Rows are display order, `sec` 0 or 1, SSIDs JSON-escaped. Other screens stay `{"screen","key"}`. The socket reply buffer grows so a list is not truncated.
- `tools/hookc.c` is a host client (`make dev`, `out/bin/hookc`). It is not in `FRAME_SRCS` or the install manifest. `text -` and `text -f PATH` strip one trailing newline and reject an embedded newline, a NUL, or more than 256 bytes. Errors do not include the payload or the path. `platform/dev_hook.c` does not log text.

## Tests

- `tests/test_dev_hook.c`: secured validation, coexistence both ways, other wifi states and `fault clear` reset both, `connect` does not, query order and escaping, hookc stdin and file with the secret absent from stderr and the hook log.
- `docs/HOOKS.md` examples are `Example Net` and `example-pass-123` only.
- Finish with `rm -rf out; make test` (userns SKIP is expected) and `make frame-hook-check`.

## Out

- tls, timepol, timeset, install manifest and script, `backend/wpa_ctrl.c`, secrets, `source_live.c`, `synology.c`, `known-failing.txt`.
- Network, adb, fastboot, anything under `~/pf1007`. Push.
