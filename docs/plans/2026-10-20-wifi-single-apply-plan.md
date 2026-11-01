# Single Wi-Fi apply path

## Decision

Keep `/config/secrets/wifi.conf` plus the `/run/pf1007/wpa-reapply` touch as the only apply. Drop live `ADD_NETWORK` / `SET_NETWORK` / `SELECT_NETWORK` / `RECONFIGURE`.

The live commands and the watcher both associate. The watcher runs about 1.5 s after the touch and deauths the association the UI just made, so the net id climbs. The file is what survives reboot, and `wpa-gen` is what validates it (`psk` 64 hex, `ssid_hex`, `key_mgmt` exactly `NONE` or `WPA-PSK`). A live-only path would still have to write that file, and the write is what schedules the second apply.

Control-socket reads stay: `ATTACH`, scan, `STATUS`, and ctrl events. Default socket path stays `/run/wpa_supplicant/wlan0`.

## Apply

An explicit connect writes the hex-only file, then touches reapply, then waits for `CTRL-EVENT-CONNECTED` and `wpa_state=COMPLETED` with the existing join / resolv deadlines. Success does not write again. Wrong key, not found, join timeout, and cancel restore the previous file and touch reapply once more so the watcher reloads it. A failed touch leaves the new file for next boot and reports failure (the link was not reloaded).

## Already connected

Choosing an SSID that `STATUS` shows as `COMPLETED` shows Connected, and a tap on that row does not apply. A block in `wifi.conf` that is not associated shows Saved (see `docs/plans/2026-10-20-saved-not-connected-plan.md`). A tap on that saved row joins with the stored credentials and does not open the password screen (`docs/plans/2026-10-26-wifi-saved-tap-plan.md`). An explicit `pf_wpa_connect` (a new join) still applies, so repeated joins do not grow a net id only because no `ADD_NETWORK` is sent.

## Tests

Host mock: one successful connect is one `wifi.conf` rename and one reapply create, and the transcript has no add/set/select/reconfigure. Three connects leave the mock net id at 0. Wrong key, not found, and the join deadline still report. Default ctrl path is pinned. `backend/wpa_ctrl.c` has no `ADD_NETWORK`, `SELECT_NETWORK`, or `RECONFIGURE` strings.

UI: there is no flow harness here (`docs/flows/FLOWS.md` is the spec only). A host UI test opens Settings → Wi-Fi while the SSID is already the saved network and expects the list, Connected, and no connect call. The socket half of that case lives in the wpa mock test.

## Out of scope

No commit, push, or device access. No change to `wpa-gen` or the root watcher.
