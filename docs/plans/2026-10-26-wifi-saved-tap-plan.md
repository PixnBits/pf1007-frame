# A saved network that is not connected can be tapped

## Goal

On the Wi-Fi list, a saved row that is not the associated network is tappable and shows a chevron. The tap joins that network with the credentials already in `wifi.conf`, through the existing chosen block, reapply marker, wait, and rollback. The password screen stays closed. The row for the network the frame is already on does not start a join.

## Wrong if

- A saved, non-connected, non-disabled row has no chevron, is not a hit, or does nothing on tap.
- The tap opens the password screen, or `begin_connect` / an empty password is used for that join (empty means open and would drop the stored `psk`).
- The stored `psk` or `key_mgmt` is replaced. `key_changed` must stay 0 so the marker is not emptied.
- The join uses `select_network` or disables another network.
- The marker is empty on a switch to a different SSID. It is one line, `ssid_hex=` of that SSID, same as a password join that does not change the key.
- A failed join leaves the new file or a non-empty marker. Rollback is the existing snapshot restore and an empty marker.
- The connected row starts a join, or its row model grows a chevron. It stays a hit so the handler can log and return.
- The tap log line contains an SSID, `ssid_hex`, a `psk`, or any other secret.
- An unsaved open row or an unsaved secured row changes screen. SAE-only stays disabled and not tappable.
- `tools/frame/*` changes. `tests/flows/known-failing.txt` grows.

## Decisions

- `pf_wpa_connect_saved` / `be_wifi_connect_saved` set `conn_keep`, then the existing `apply_join` and the same wait tail as `pf_wpa_connect`. `conn_keep` requires the block, normalizes it in place, does not take a typed password, and leaves `key_changed` at 0. Chosen moves to that block. An unknown SSID returns `BE_ERR` and does not rewrite the file.
- `begin_connect` still returns when the SSID is joined or saved. The saved tap calls `begin_saved_connect` instead. A retry on 04e for that attempt calls it again.
- `hit_off` drops only a missing or disabled row. The row model and the chevron still treat the connected row as not tappable.
- One log line: `pf1007: wifi tap row state=saved` or `state=connected skip` (also missing, disabled, open, new). No names and no secrets.

## Tests

- `wifi_saved_disconnected`: Saved row is tappable with an arrow. The tap lands on 04, not the password screen, and the fake connect count goes up. The fake does not rewrite `wifi.conf`.
- Connected row model stays not tappable, and the screen stays on the list.
- `test_wpa`: a saved switch keeps both `psk` values, sets `chosen=1` on the requested block, writes that `ssid_hex` marker, and finishes `BE_OK`. A `WRONG_KEY` for that SSID restores the planted file and leaves the marker empty. An unknown SSID does not rewrite the file.
- Flow UI: tap the connected row (log skip, stay on the list), tap the saved row (log saved, 04, no password screen), then chosen, both keys, and the marker.

## Files

- `backend/wpa_ctrl.c`, `backend/wpa_ctrl.h`, `backend/backend.h`
- `backend/wifi_wpa.c`, `backend/backend_fake.c`, `backend/backend_stub.c`
- `ui/app.c`
- `tests/test_wpa.c`, `tests/test_touch_asan.c`, `tests/flow_run.c`, `tests/flow_run.h`, `tests/flow_main.c`
- `docs/HOOKS.md`, `docs/flows/FLOWS.md`, `docs/OPEN_QUESTIONS.md`
