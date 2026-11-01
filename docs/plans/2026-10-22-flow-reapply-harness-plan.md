# Flow harness follows single-apply Wi-Fi

## Decision

Host flows join through the real client: write `secrets/wifi.conf`, touch `wpa-reapply`, wait for `CTRL-EVENT-CONNECTED`, then `STATUS` `COMPLETED`, then resolv. The fake is the watcher. It does not treat the file as the link by itself.

`be_wifi_link_up` stays the association flag. `be_wifi_status` stays link or a `COMPLETED` reply with a non-empty SSID. No `wifi.conf` fallback. No `SET_NETWORK` on the product path.

## In

- `tests/fake_wpa.c`: on a new `wpa-reapply` mtime, parse v=1 and associate the block this apply added. Emit `CTRL-EVENT-CONNECTED`. `FAKE_WPA_WRONG` emits `WRONG_KEY` once. `FAKE_WPA_SILENT` emits nothing. No usable block drops the association and emits `DISCONNECTED`. `fake_wpa_reboot` with a saved block reports `COMPLETED` and does not emit; no file reports `DISCONNECTED`.
- `tests/flow_run.c`: `join_smith` returns only after `be_wifi_link_up` (or a failed `connect_take`). A `STATUS` hit during the attempt is not success.
- `tests/test_fake_wpa.c`: after reapply, `STATUS` is `COMPLETED` for the loaded SSID.

## Out

- Product `backend/` unless a flow still fails for a product reason. Keep the CISO clear of `sta_completed` / `sta_ssid` on any reply that is not `COMPLETED` with a non-empty SSID. Keep `pf_wifi_conf_first_ssid` deleted.
- `tests/check_known_failing.sh`. `known-failing.txt` may only shrink.
- `test_timeset_harden` namespace failures on this host.

## Tests

- Quoted `psk` still `FAIL`. Reapply of a bad block then a good block loads the good SSID and `STATUS` is `COMPLETED` for it. Reboot with no file is `DISCONNECTED`. Reboot with one block is `COMPLETED`.
- Flows: 26 pass, F12 pending, F02 known-failing. F05–F10, F22, F24, F27 stay on the link after join. F23 step 8 is `04x` (`BE_UNREACHABLE`), not `04e`.
