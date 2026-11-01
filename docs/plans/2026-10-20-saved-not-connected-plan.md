# Saved is not connected

The label rule below still holds. A saved row that is not associated is tappable and joins with the stored credentials (`docs/plans/2026-10-26-wifi-saved-tap-plan.md`). The connected row does not start a join.

Lesson: `~/.grok/lessons/pf1007-frame-wifi-apply/saved-is-not-connected.md`.

## Goal

A network stored in `secrets/wifi.conf` is saved. It is connected only when the link is up, or a wpa `STATUS` reply says `wpa_state=COMPLETED` and the `ssid=` line is that SSID. The Wi-Fi row says Saved when it is saved and not connected. The password screen may still stay closed for a saved SSID.

## Wrong if

- `pf_wpa_status` or the fake `be_wifi_status` fills `connected` or the SSID from `pf_wifi_conf_first_ssid`.
- `pf_wpa_already` or `be_wifi_joined` returns 1 for a saved SSID that is not associated.
- A saved, disconnected row is labeled Connected.
- The password skip for a saved SSID is keyed only on joined.
- `touch_reapply` follows a symlink or treats a non-regular file as the trigger.
- `docs/HOOKS.md` still omits the UI's 4 KiB `wifi.conf` cap.

## Decisions

- Connected sources are `link_up` with `link_ssid`, or the last `STATUS` reply with `wpa_state` exactly `COMPLETED` and a non-empty `ssid=` line copied into `sta_ssid`. `strcmp` is the SSID match.
- `be_wifi_saved(const char *ssid)` is the saved flag. `pf_wpa_saved` is the same check for the wpa tests. The fake and the stub implement `be_wifi_saved`. The fake does not treat the file as connected.
- The list label is Connected only when joined. Otherwise a saved SSID is Saved. `begin_connect` skips when joined or saved, and a saved row does not open the password screen.
- `touch_reapply` adds `O_NOFOLLOW|O_NONBLOCK` to the existing open flags, then `fstat` and `S_ISREG`. Otherwise it closes and fails.
- The UI read and write buffers for `wifi.conf` are 4096 bytes. A write that does not fit fails. A read keeps at most 4095 bytes. `wpa-gen`'s 8 KiB refusal stays as it is.

## Tests

- `test_saved_disconnected`: `wifi.conf` has the SSID, a fresh `STATUS` returns `wpa_state=DISCONNECTED`. Status `connected` is 0 and the SSID buffer is empty, `pf_wpa_already` is 0, `pf_wpa_saved` is 1.
- UI `wifi_saved_disconnected`: the same file with no live association. Settings says Not connected. The row label is Saved. A later change makes that tap join; see `docs/plans/2026-10-26-wifi-saved-tap-plan.md`.
- The existing STATUS `COMPLETED` case still reports connected and `pf_wpa_already` 1.

## Files

- `backend/wpa_ctrl.c`, `backend/wpa_ctrl.h`, `backend/backend.h`
- `backend/wifi_wpa.c`, `backend/backend_fake.c`, `backend/backend_stub.c`
- `ui/app.c`, `tests/test_wpa.c`, `tests/test_touch_asan.c`
- `docs/HOOKS.md`
