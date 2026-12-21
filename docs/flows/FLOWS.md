# PF1007 UI flow tests (LVGL v9, 1280x800 landscape)

## Header
- **Derived from:** `/workspace/pf1007-design/first-boot/src/SPEC.tmpl.md` **v6.9 (2026-10-18)**, with `layout.json` (target ids and copy) and `hitmaps.py`. The working tree is byte-identical to the held package `pf1007-first-boot-design-v6.9.tgz` (`src/` diff: no differences). Rows that only exist in v6.9 are tagged **[v6.9]**. A build tested against v6.8 should skip or expect-fail them.
- **Build-check rulings applied:** f17fd20 CHECK.md (B2: 12 from the slideshow must draw; M1: 12 closes after 30 s; M2: pagers work; M7: Settings rows open; M3: 08 Never↔Scheduled re-derives state), and 0e70376 DELTA.md (N1: 36/02 row style comes from network state, not row index; N2: the 05s row shows the status word and subtitle). Open spec items from those checks (S-3, S-7) and every formerly open cell are settled by `RULINGS-v6.9.md` (R1–R22), cited as [Rn].
- **Conventions**
  - Orientation: landscape R0 (shipping fixed, §8). Theme doesn't matter.
  - `input`: `tap <target_id> "<label>"` (ids from `layout.json`/hitmaps), `type "<text>"` (keyboard keys, then the action key), `hold <target_id> Ns`, `wait Ns` / `wait until <event>`, `key POWER short|long`, `fake: <backend condition>` (precondition injected by the test backend).
  - `expected`: the screen id after the step, then quoted visible copy. "Toast": **the spec defines no toasts.** Feedback is screens, inline `err` help, status rows and room chips. So `toasts_errors` lists inline errors and chips, or `none`.
  - The ellipsis in the copy is the single character "…". Curly quotes/apostrophes are as in `layout.json`.
  - Example data only: SSID `Smith Home`, Wi-Fi password `example-pass-123`, wrong password `wrong-pass-999`, share link `https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe` (second source `smithcabin.example.invalid`), NTP host `ntp.example.invalid`, example zone `Europe/Berlin` [R22], share password `example-share-pw`. These are spec example values, not real credentials.
  - `files_saved`: `config` keys per [R18]. `config` = `/config/config.json` (JSON, 0600, atomic write: temp file + fsync + rename) on the config partition p3 (mount point `/config` provisional, as for `/config/ui/quick_restarts`).
  - [Rn] = settled by ruling n in `RULINGS-v6.9.md` (to be folded into spec v6.9); assert as written.

### Screen-id legend
| id | screen | id | screen |
|---|---|---|---|
| B0/B1/B2 | boot image / "Starting" / "Still starting" | 20 | slideshow (zones prev/centre/next) |
| 01 | Welcome | 20t | controls band (8 s) |
| 02 / 02-looking / 02-scanning | Wi-Fi list / looking / still scanning | 20c / 20p / 20s / 20w / 20x / 20e / 20l / 20d | caption / paused / sync problem / no Wi-Fi / sample photos / no photos / loading / woken at night chips |
| 02e | no networks / Wi-Fi isn't working | 30 / 30p2 | Settings page 1 / page 2 [v6.9] |
| 02o | open-network warning (§6; mockup pending in v6.9) [R13] | 31 | Settings → Slideshow |
| 06z | clock not set (Synology check) [R2] | 11v | previous-version confirm (§19 U5; mockup pending in v6.9) [R13] |
| 03n | network-name keyboard (§6; mockup pending in v6.9) [R13] | 32 | About & updates |
| 03 | Wi-Fi password keyboard | 33 | Screen & colors |
| 04 / 04s / 04e / 04x | connecting / connected / wrong password / no address·no clock | 34 | Rotation |
| 05 / 05b / 05e / 05m / 05s / 05y | sources / with problem / empty / code mismatch / Settings mode / syncing | 35 | Restart or reset |
| 06a / 06k / 06kp | Synology form / link keyboard / password keyboard | 36 | Settings → Wi-Fi |
| 06c / 06s | checking the link / source added | 37 / 37p2 / 37r / 37c | Time zone / page 2 / regions / cities [v6.9] |
| 06av / 06aw / 06x / 06e / 06r / 06f / 06w / 06t | bad link / bad password / link expired / unreachable / relay down / cert invalid / no Wi-Fi / confirm code | 38 / 38e / 38h / 38u | Night time / equal times / 24 h / setup mode [v6.9] |
| 07 / 07y / 07z / 07c / 07h / 07l | detail / syncing / storage full / remove panel / holding / last source | 08 / 08n / 08a | preferences / Never / Sounds (hidden v1) |
| 09 | Done | 10 | Settings hold (slideshow) |
| 11 | Reset this frame? | 12 | power menu "Frame menu" |
| MSG | transient 04-template message: "Restarting…", "Turning off…", "Resetting…" (§6, not rendered) | | |

---

## F01 First-boot setup (happy path)
Precondition: no `config` except preloaded sources `smithphotos`, `smithcabin` (both reachable, `tls = ca`); `setup_done` unset; AP `Smith Home` (WPA2) in range.

| step | screen_id | input | expected |
|---|---|---|---|
| 1 | B0→B1 | power on | B0 boot image (no text). B1 "Starting" only if UI start > 1 s; then 01 |
| 2 | 01 | wait | 01 "Welcome to / your photo frame", "Let's get it connected. It takes about 5 minutes." "You'll need your Wi-Fi password." Passive scan starts silently |
| 3 | 01 | tap `start` "Let's start" | 02 (or 02-looking "Looking for Wi-Fi" if cache empty/stale; `scan` disabled) "Step 1 of 3" "Choose your Wi-Fi" |
| 4 | 02 | tap `net[0]` "Smith Home" (Secured) | 03 "Password for “Smith Home”", field masked, `Connect` disabled (< 8 chars) |
| 5 | 03 | type "example-pass-123" | field shows "•" per char; `Connect` enabled at ≥ 8 chars |
| 6 | 03 | tap `key.Connect` | 04 "Connecting…" / "Connecting to “Smith Home”"; steps "Joining the network", "Getting an address", "Setting the clock" go ring→dots→check |
| 7 | 04 | wait until all 3 done | 04s "Connected" / "Connected to “Smith Home”" / "Signal: good. Clock set. Next, the frame checks your photo sources." No auto-advance |
| 8 | 04s | tap `continue` "Continue" | 05 "Step 2 of 3" "Your photo sources"; rows start "Checking" ("Synology NAS · checking"), then "Ready" "Synology NAS · 1,284 photos"; note "Set up by your helper. Tap a source to see its details or remove it." |
| 9 | 05 | tap `continue` "Continue" | 08 "Step 3 of 3" "A few choices": 1 minute, Shuffle On, Scheduled "10:00 PM – 7:00 AM", Brightness Auto, Colors Auto |
| 10 | 08 | tap `continue` "Continue" | 09 "You’re all set"; "This frame connects only to": Wi-Fi Smith Home, Synology NAS smithphotos.example.invalid, smithcabin.example.invalid, Clock ntp.example.invalid; "Getting photos" bar + count; `start` disabled until ≥ 1 photo cached |
| 11 | 09 | wait until ≥ 1 photo cached | `start` "Start slideshow" enabled |
| 12 | 09 | tap `start` "Start slideshow" | 20 slideshow (20c caption on first photo with Briefly captions) |

end_state:
```
final_screen: 20
wifi: connected (Smith Home)
files_saved: /config/config.json (0600, atomic): wifi.ssid="Smith Home", wifi.psk at 04s (address + clock obtained) [R18]; on 08 Continue: slideshow.interval_s=60, slideshow.shuffle=true, slideshow.captions="briefly", sleep.mode="scheduled", sleep.off="22:00", sleep.on="07:00", sleep.dark=true, screen.brightness="auto", screen.theme="auto"; setup_done=1 at 09 Start
toasts_errors: none
```

## F02 Wi-Fi join (incl. scanning states)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 02-looking | enter 02 with empty/stale cache (> 2 min) | single row "Looking for Wi-Fi" (dots, no ellipsis); `scan` "Scan again" disabled; `type-name` active; no pager |
| 2 | 02-scanning | wait while the first passive pass runs | brief scanning state (may last < 1 s on hardware; the harness must not fail if it is never observed) |
| 3 | 02 | wait until the first pass ends | rows by signal, no "Still looking for networks" row; WPA3-only `net[2]` "Nguyen-WPA3" "Not supported yet" disabled (no target, no chevron); secured rows "Secured"; pager "1 of 2". Later background passes (every 10 s) never return to 02-scanning [R23] |
| 4 | 02 | tap `page.next` | list region shows rows 5+; page label "2 of 2"; `page.prev` enabled (f17fd20 M2) |
| 5 | 02 | tap `page.prev` | page "1 of 2" |
| 6 | 02 | tap `scan` "Scan again" | active scan; 02-scanning with existing rows plus last-slot "Still looking for networks" (no target) may show while the rescan runs; then 02 with that row removed and one re-sort [R23] |
| 7 | 02 | tap `net[0]` "Smith Home" | 03 |
| 8 | 03 | tap `show` "Show" | password visible for 5 s, then masked |
| 9 | 03 | type "example-pass-123", tap `key.Connect` | 04 → 04s "Connected to “Smith Home”" |

end_state:
```
final_screen: 04s
wifi: connected (Smith Home)
files_saved: wifi.ssid="Smith Home", wifi.psk in /config/config.json (0600) before 04s shows [R18]
toasts_errors: none
```

## F03 Leave Wi-Fi screen and return (must stay connected)
Precondition: setup done, connected to `Smith Home`, Settings 30 open.

| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `set.wifi` "Wi-Fi" (value "Smith Home") | 36 "Wi-Fi"; first row "Smith Home" meta "Connected" (`ok`, check), no target; others normal by network state (0e70376 N1) |
| 2 | 36 | tap `back` "Back" | 30 page 1; `set.wifi` value still "Smith Home" |
| 3 | 30 | tap `set.wifi` | 36; "Smith Home" still first, "Connected" |
| 4 | 36 | tap `net[1]` "Smith Home 5G" | 03 "Password for “Smith Home 5G”" (title format per 03) |
| 5 | 03 | tap `back` | 36 (§5 36: Back from 03 returns here); "Smith Home" still "Connected" |
| 6 | 36 | tap `back` | 30; value "Smith Home" |
| 7 | 30 | wait 2 min without a touch | 20; no 20w chip (still connected) |

end_state:
```
final_screen: 20
wifi: unchanged (connected, Smith Home)
files_saved: none
toasts_errors: none. The Smith Home link stays up while 03 is open for another SSID; it drops only on `key.Connect` [R5]
```

## F04 Wi-Fi wrong password
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 02 | tap `net[0]` "Smith Home" | 03 |
| 2 | 03 | type "wrong-pass-999", tap `key.Connect` | 04 "Joining the network" busy |
| 3 | 04 | wait until auth fail / 4-way handshake timeout (≤ 20 s) | 04e "Couldn’t connect" / "The password didn’t work" / "“Smith Home” didn't accept that password. Passwords are case-sensitive: check capital letters and look for it on the router's sticker." |
| 4 | 04e | tap `retry` "Try again" | 03 with previous text kept, caret at end |
| 5 | 03 | backspace ×14, type "example-pass-123", tap `key.Connect` | 04 → 04s |
| 6 | (alt from 3) 04e | tap `other-net` "Choose another network" | 02 |
| 7 | (alt from 3) 04e | tap `back` | 02 |

end_state:
```
final_screen: 04s (main path) / 02 (alt)
wifi: connected after step 5; not connected on alt paths
files_saved: Wi-Fi credentials only after the success at step 5; nothing on failure
toasts_errors: 04e screen (no toast). Settings mode (from 36): 04e Back and "Choose another network" → 36, not 02; the previous network is restored [R5]
```

## F05 Synology add: OK
Precondition: on 05 (setup) with Wi-Fi up and the clock set. The test NAS presents a CA-valid cert, and the share opens.

| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 05 | tap `add` "Add a source" | 06a "Synology NAS"; Share link pre-filled "https://"; Link password empty; `connect` disabled (link is only "https://") |
| 2 | 06a | tap `link` "Share link" | 06k "Share link", URL layer (`/`, `.com`, `.`, `-`, `Next`) |
| 3 | 06k | type "smithphotos.example.invalid/mo/sharing/Xk4pR2mQe", tap `key.Next` | format check passes → 06a; field shows link (cut with "…" at right) |
| 4 | 06a | tap `password` "Link password" | 06kp "Link password", masked, `Done` enabled even if empty |
| 5 | 06kp | type "example-share-pw", tap `key.Done` | 06a; password masked "•" |
| 6 | 06a | tap `connect` "Connect" | 06c "Checking the link…" / "Contacting “smithphotos”"; steps "Finding the NAS", "Checking its certificate", "Opening the shared album" |
| 7 | 06c | wait until all ok | 06s "Source added" / "“Lake Tahoe” on smithphotos" / "1,284 photos. The frame copies them in the background, which takes about 30 minutes. Photos already on the frame keep showing meanwhile." |
| 8 | 06s | tap `continue` "Continue" | 05 with the new source row "Lake Tahoe"/"smithphotos" (checks re-run on entry) |
| 9 | (variant, Settings mode) 06s | tap `continue` | 05s with the new row; 30 value "3 sources" after Back |

end_state:
```
final_screen: 05 (setup) / 05s (Settings mode)
wifi: unchanged (connected, Smith Home)
files_saved: new sources[] entry in /config/config.json (0600, atomic) written when 06c succeeds, before 06s: sources[n].url="https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe", sources[n].password="example-share-pw", sources[n].tls="ca" [R18]
toasts_errors: none
```

## F06 Synology add: wrong password
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 06a | enter link as F05, password "wrong-pass-999", tap `connect` | 06c |
| 2 | 06c | fake: share rejects password | 06aw: Link password label + underline `err`; help "The share password didn’t open the link. It’s case-sensitive: check capital letters with your helper." Link kept; password kept masked |
| 3 | 06aw | tap `password`, clear, type "example-share-pw", `Done`, tap `connect` | 06c → 06s |
| 4 | (variant) 06a | empty password on a protected link, `connect` | 06aw help "This link has a password. Type it in Link password." |
| 5 | (variant) 06aw | 5 wrong passwords within 10 min | help "Wait a minute, then try again."; `connect` inactive 60 s |
| 6 | (variant) 06c | fake: relay down + wrong password | 06r (not 06aw): password never judged without reaching the NAS [R1] |
| 7 | (variant) 06c | fake: clock not set / cert invalid + wrong password | 06z / 06f, not 06aw [R1] |

end_state:
```
final_screen: 06s (after fix) / 06aw (variants)
wifi: unchanged
files_saved: none on failure; source saved only on success
toasts_errors: inline 06aw help in err
```

## F07 Synology add: NAS unreachable
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 06a | valid link + password, tap `connect` | 06c |
| 2 | 06c | fake: address found, NAS doesn't answer (20 s) | 06e "Can’t reach your NAS" / "“smithphotos” didn’t answer" / "The Wi-Fi is working, but the NAS didn't respond. It may be switched off or asleep, or the link may be misspelled. Your helper can check it." |
| 3 | 06e | tap `retry` "Try again" | 06c |
| 4 | 06e | tap `skip` "Don’t add it" | 05e, nothing added |
| 5 | (alt) 06e | tap `back` | 06a |

end_state:
```
final_screen: 05e (skip) / 06c (retry) / 06a (back)
wifi: unchanged
files_saved: none
toasts_errors: 06e screen
```

## F08 Synology add: clock not set
Precondition: Wi-Fi up, NTP not yet answered.

| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 06a | valid link, tap `connect` | 06c |
| 2 | 06c | fake: no NTP answer | "Checking its certificate" stays busy: it waits for NTP and does not fail (§5 06c, §5 05) |
| 3 | 06c | fake: NTP answers | certificate check continues → 06s |
| 4 | 06c | NTP never answers for 30 s | 06z "Can’t set the clock" failure screen; `retry` "Try again" → 06c, `edit` "Edit details" → 06a (link + masked password kept) [R2, R3] |
| 5 | 06c | tap `cancel` "Cancel" | 06a, nothing saved; link and password kept, password masked [R3] |

end_state:
```
final_screen: 06s (NTP arrives) / 06z (no NTP in 30 s) / 06a (Cancel)
wifi: unchanged
files_saved: source only on 06s
toasts_errors: 06z failure screen in the timeout case; none otherwise
```

## F09 Synology add: "Edit details" keeps the entered fields
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 06a | link "https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe", password "example-share-pw", tap `connect` | 06c |
| 2 | 06c | fake: NAS doesn't answer | 06e |
| 3 | 06e | tap `edit` "Edit details" | 06a. Link "https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe" and password (masked "•" ×16) still hold the typed values [R3] |
| 4 | 06a | tap `link` | 06k with the field text and caret at end |
| 5 | 06k | tap `back` | 06a, edit kept (§1 Back: 06k→06a keeps the edit) |

end_state:
```
final_screen: 06a (link and masked password kept; `connect` enabled)
wifi: unchanged (connected)
files_saved: none (no sources[] entry added)
toasts_errors: none
```

## F10 Power menu
Precondition: slideshow 20 running.

| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 20 | key POWER held 1.0–1.49 s | nothing (dead band) |
| 2 | 20 | key POWER held ≥ 1.5 s | 12 opens at 1.5 s while held: "Power button" / "Frame menu"; rows `pm.settings` "Settings" ("Photo sources, Wi-Fi and choices"), `pm.restart` "Restart"; "This menu closes by itself in 30 seconds."; `pm.off` "Hold to turn off", `pm.cancel` "Cancel". Must be drawn over the slideshow (f17fd20 B2) |
| 3 | 12 | tap `pm.cancel` | 20, per Return from Settings: same photo, bar hidden, gesture state reset, full interval restarts, 20p 10 s if paused [R7] |
| 4 | 20→12 | long press again, then wait 30 s | 20 (f17fd20 M1), same return state as step 3 [R7] |
| 4a | (variant) 03→12 | long press during setup, then `pm.cancel` or wait 30 s | 03, typed text kept [R7] |
| 5 | 20→12 | long press, then key POWER short | Cancel → 20 |
| 6 | 20→12 | long press, tap `pm.settings` | 30 |
| 7 | 12 | hold `pm.off` < 0.5 s | label "Keep holding…" for 2 s; nothing else |
| 8 | 12 | hold `pm.off` 2 s | MSG "Turning off…"; sync stops, writes finish, unmount, PMIC off; screen dark only when safe |
| 9 | 20 | key POWER short (< 1 s) | screen off (backlight 0), slideshow paused; next short press / any touch → on, resumes |

end_state:
```
final_screen: off (step 8) / 20 / 30
wifi: unchanged
files_saved: none
toasts_errors: none. 12 opened during setup: Cancel/timeout/short press return to the setup screen it came from [R7]
```

## F11 Restart
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 12 | tap `pm.restart` "Restart" (no hold) | MSG "Restarting…"; atomic writes finish, `sync`, reboot |
| 2 | B0/B1 | wait | boot splash; `quick_restarts` incremented (if `upgrade_available=0`), cleared after 30 s uptime |
| 3 | 20 | wait | slideshow (setup_done=1) |
| 4 | 35 | (alt) tap `rr.restart` "Restart" | same as step 1 (35 = 12's rows) |
| 5 | B0 | restart 3× within 30 s of each splash | 11 "Reset this frame?" instead of slideshow (T2) |

end_state:
```
final_screen: 20 (or 11 after 3 quick restarts)
wifi: unchanged (reconnects with saved credentials; no reconnect UI; 20w chip only per existing rules while not connected) [R6]
files_saved: /config/ui/quick_restarts (fsync + atomic rename; mount point provisional)
toasts_errors: none
```

## F12 Reset (factory reset)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30p2 | tap `set.power` "Restart or reset" | 35 "Restart or reset" |
| 2 | 35 | tap `rr.reset` "Reset this frame…" | 11 "Recovery" / "Reset this frame?" / "Back to first-time setup: Wi-Fi and your choices are erased."; `rec.erase` "Also erase photo sources" unchecked; note "Photo sources and their downloaded photos are kept."; "If you do nothing, the frame starts normally in 60 seconds." |
| 3 | 11 | tap `rec.erase` | checked; note "Everything is erased, including photos. Sources must be added again." |
| 4 | 11 | tap `rec.erase` | unchecked; note back to "Photo sources and their downloaded photos are kept." |
| 5 | 11 | hold `rec.reset` "Hold to reset" < 3 s, release | resets to idle; nothing erased |
| 6 | 11 | hold `rec.reset` 3 s | MSG "Resetting…", config rewritten atomically, `sync`, reboot |
| 7 | 01 | wait | 01 Welcome (Wi-Fi and prefs gone); after Wi-Fi, 05 shows the kept sources |
| 8 | (alt) 11 | tap `rec.cancel` or wait 60 s | 20 (normal), nothing changed |
| 9 | (alt) 11 | checked + hold 3 s | reboot → 01; setup later reaches 05e |

end_state:
```
final_screen: 01
wifi: not connected (networks + passwords erased)
files_saved: config rewritten: erased Wi-Fi, prefs, theme/brightness/orientation, time.zone, time.format, setup_done; kept sources+pins+cache (unchecked) or all erased incl. cache and kept-photos groups (checked)
toasts_errors: none
```

## F13 Settings → Photo sources (05s)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `set.sources` (value "2 sources") | 05s "Photo sources", no step label, no Continue; checks run; rows show status word + subtitle (0e70376 N2) |
| 2 | 05s | tap `src[0]` "smithphotos" | 07 "smithphotos": Type "Synology shared album", Link, Password "Saved (hidden)", Certificate "Valid · name matches", Status |
| 3 | 07 | tap `check` "Check again" | Status row repaints with busy, then result |
| 4 | 07 | tap `done` "Done" | 05s |
| 5 | 05s | tap `add` "Add a source" | 06a (Back → 05s) |
| 6 | 06a | tap `back` | 05s |
| 7 | 05s | tap `back` | 30 page 1 |

end_state:
```
final_screen: 30
wifi: unchanged
files_saved: none
toasts_errors: none
```

## F14 Settings → Wi-Fi (36): change network
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `set.wifi` | 36 (see F03) |
| 2 | 36 | tap `page.next` / `page.prev` | page "2 of 2"/"1 of 2" (pager works) |
| 3 | 36 | tap `net[3]` "NETGEAR-42", type "example-pass-123", `Connect` | 04 → success |
| 4 | 04 | wait success | 04s "Connected to “NETGEAR-42”" shown briefly (2 s, no Continue needed), then 36 with "NETGEAR-42" first, "Connected" [R4] |
| 4a | (variant) 04 | tap `cancel` | 36; previous network Smith Home reconnected [R5] |
| 4b | (variant) 04 | fake: join fails / wrong password | 04e; Back or `other-net` → 36; Smith Home reconnected; saved credentials unchanged [R5] |
| 5 | 36 | tap `back` | 30, value "NETGEAR-42" |

end_state:
```
final_screen: 30
wifi: connected (NETGEAR-42); whether Smith Home stays saved: spec says never forgotten (no Forget in v1)
files_saved: wifi.ssid="NETGEAR-42", wifi.psk="example-pass-123" (0600, atomic) at 04s; previous Smith Home entry kept [R18]
toasts_errors: none
```

## F15 Settings → Slideshow (31)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `set.slideshow` ("Every minute, shuffled") | 31 "Slideshow": "Change photo every" 1 minute, "Shuffle photos" On, "Captions" Briefly; note "Briefly: the album name and date show for 8 seconds when the photo changes. Changes are saved right away." |
| 2 | 31 | tap `interval.plus` | value "5 minutes" (next in 5 s…1 day list), slideshow.interval_s=300 saved at once |
| 3 | 31 | tap `interval.minus` | "1 minute" |
| 4 | 31 | tap `shuffle[1]` "Off" | Off selected, saved |
| 5 | 31 | tap `captions[2]` "Always" | Always selected, saved |
| 6 | 31 | tap `back` | 30; `set.slideshow` value "Every minute, in order" [R14] |
| 7 | 31 | (variant) at 5 s / 1 day | `interval.minus` / `interval.plus` dimmed (`text-3`), no hit; value stays [R15] |

end_state:
```
final_screen: 30 (page 1, `set.slideshow` value "Every minute, in order")
wifi: unchanged
files_saved: on each change (atomic): slideshow.interval_s=300 then 60, slideshow.shuffle=false, slideshow.captions="always" [R18]
toasts_errors: none. Stepper clamps at 5 s / 1 day with the end button dimmed [R15]
```

## F16 Settings → Screen & colors (33) + Night time (38) [38 is v6.9]
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `set.screen` ("Room light, off at night") | 33 "Screen & colors"; "Screen off at night" "10:00 PM – 7:00 AM", Scheduled; Brightness Auto; Colors Room; "Changes are saved right away." |
| 2 | 33 | tap `brightness[3]` "High" | High selected, 90 % PWM at once, saved |
| 3 | 33 | tap `theme[3]` "Night" | whole-screen repaint in Night theme, saved |
| 4 | 33 | tap `sleep.mode[1]` "Never" | value "Never: the screen stays on"; `sleep.change` disabled |
| 5 | 33 | tap `sleep.mode[0]` "Scheduled" | value "10:00 PM – 7:00 AM" restored; Change enabled (f17fd20 M3) |
| 6 | 33 | tap `sleep.change` "Change" | 38 "Night time" [v6.9]; summary "Screen off 10:00 PM – 7:00 AM", "That’s 9 hours. It also turns off when the room has been dark for 10 minutes. A touch wakes it for 5 minutes." |
| 7 | 38 | tap `off.plus` | "10:15 PM"; summary updates; written at finger-up |
| 8 | 38 | tap `dark[1]` "Off" | dark sentence dropped from summary; saved |
| 9 | 38 | tap `back` | 33, value "10:15 PM – 7:00 AM" |
| 10 | 33 | tap `back` | 30 page 1; `set.screen` value "High, off at night" [R14] |

end_state:
```
final_screen: 30
wifi: unchanged
files_saved: sleep.off ("22:15"), sleep.dark (off) per 38 press; screen.brightness="high", screen.theme="night", sleep.mode="never" then "scheduled" [R18]
toasts_errors: none
```

## F17 Settings → Rotation (34)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `set.rotation` ("Landscape") | 34 "Rotation": "Turn the picture"; `rot[0]` "Automatic" disabled; Landscape selected; note "Automatic isn’t available yet: …" |
| 2 | 34 | tap `rot[0]` | nothing (no target) |
| 3 | 34 | tap `rot[2]` "Portrait" | Portrait (R90) selected, saved; rotation redraw (full render + one blit) |
| 4 | 34 | tap `back` | 30 in portrait layout (all 9 rows, no pager); value "Portrait" [R14] |

end_state:
```
final_screen: 30 (portrait layout, all 9 rows, `set.rotation` value "Portrait")
wifi: unchanged
files_saved: orientation.fixed="R90" (atomic); orientation.enabled unchanged = 0 [R18]
toasts_errors: none
```

## F18 Settings → Time zone (37/37r/37c) [v6.9]
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30 | tap `page.next` | 30p2 "2 of 2": Time zone "Berlin" (saved `Europe/Berlin`), Time format, About & updates, Restart or reset |
| 2 | 30p2 | tap `set.timezone` | 37 "Time zone", opens on page 1 (saved zone not among the seven); no row checked, `tz.other` value "Berlin"; values = time there now; "Each zone shows the time there now." |
| 3 | 37 | tap `tz[4]` "Pacific Time" | time.zone=America/Los_Angeles written; → 30p2, value "Pacific Time" |
| 4 | 30p2 | tap `set.timezone`, `page.next`, `tz.other` | 37p2 then 37r "Other time zones" (16 regions, "N places") |
| 5 | 37r | tap `region[i]` "United States" | 37c "United States", A–Z cities |
| 6 | 37c | tap a city "Detroit" | time.zone=America/Detroit; → 30p2, value "Detroit"; 37 then shows no row checked, `tz.other` value "Detroit" |
| 7 | 37r | (alt) tap last row "UTC" | Etc/UTC; → 30p2 value "UTC" |
| 8 | 37 | tap `back` | 30p2 (same page) |

end_state:
```
final_screen: 30p2
wifi: unchanged
files_saved: time.zone (IANA id), atomic, on each zone tap
toasts_errors: none (before NTP the time-value column is empty)
```

## F19 Settings → Time format (row on 30p2) [v6.9]
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30p2 | tap `clockfmt[1]` "24hr" | selected; two slots repaint; stays on 30p2 |
| 2 | 30p2 | tap `set.screen` path → 33 | sleep value "22:00 – 07:00" |
| 3 | 33 | back, back to 30p2, tap `clockfmt[0]` "12hr" | 12-hour restored |

end_state:
```
final_screen: 30p2
wifi: unchanged
files_saved: time.format = 24h then 12h
toasts_errors: none
```

## F20 Settings → About & updates (32)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30p2 | tap `set.about` ("Version 1.4.2") | 32: Version, Previous version (only if other slot valid), Wi-Fi "Smith Home, <ip>", Free space, Saved photos, Last sync; "Up to date. Last checked today at 6:00 AM." |
| 2 | 32 | tap `update.check` "Check for updates" | button "Checking…" (disabled); then "Up to date…", or "Version 1.4.3 is available." + "Install and restart" + note, or err "Couldn't check: no internet." |
| 3 | 32 | tap `back` | 30p2 |

end_state:
```
final_screen: 30p2
wifi: unchanged
files_saved: none
toasts_errors: "Couldn't check: no internet." (err status line) in the offline case. Install/progress/result screens: v1-excluded (§19 U4); `Install and restart` is not tested in v1 [R17]
```

## F21 Settings → Restart or reset (35)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 30p2 | tap `set.power` | 35: Restart, "Reset this frame…", note, `rr.off` "Hold to turn off" |
| 2 | 35 | tap `back` | 30p2 |
| 3 | 35 | hold `rr.off` 2 s | MSG "Turning off…" (same 2 s hold as 12 `pm.off`) [R8] |
| 4 | 35 | `rr.restart` / `rr.reset` | see F11 / F12 |

end_state:
```
final_screen: 30p2 (back)
wifi: unchanged
files_saved: none
toasts_errors: none
```

## F22 Settings open/close (hold, Done, timeout)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 20 | two fingers down | 10 "Keep holding for Settings", bar at 15 % |
| 2 | 10 | lift one finger at 1 s | panel restored, 20 |
| 3 | 20 | two-finger hold 3 s | 30 page 1 |
| 4 | 30 | tap `done` "Done" | 20: same photo, bar hidden, full interval restarts; caption if Briefly; 20p 10 s if paused |
| 5 | 30 | wait 2 min (5 min on keyboard screens) | 20, nothing changed |

end_state:
```
final_screen: 20
wifi: unchanged
files_saved: none
toasts_errors: none. Room chips hide while the 10 panel shows and return if the hold is cancelled [R9]
```

## F23 Other Wi-Fi paths (02e, open network, hidden SSID, 04x, cancel)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 02 | fake: passive pass + active check return 0 | 02e "No Wi-Fi networks found" / "Make sure your router is switched on and close by, then scan again. The frame works with 2.4 GHz and 5 GHz Wi-Fi." |
| 2 | 02e | tap `rescan` | active scan → 02 scanning state |
| 3 | 02e | fake: radio error | title "Wi-Fi isn't working", body "Try unplugging the frame for 10 seconds…", only `Scan again` |
| 4 | 02 | tap open row ("Open network: not private") | 02o "No password on this network" / "This network has no password. Anyone nearby could see what the frame downloads. Photos are still sent encrypted." `Back` / `Use it anyway` |
| 5 | 02o | tap `open.use` "Use it anyway" | 04; `open.back` "Back" → 02 (ids per [R13]; mockup pending in v6.9) |
| 6 | 02 | tap `type-name` "Type a name" | 03n "Network name", helper "Type the name exactly, including capitals.", action Next → 03 |
| 7 | 04 | tap `cancel` | 02, association aborted |
| 8 | 04 | fake: no DHCP | 04x "Connected, but no address" "The router didn't give the frame an address. Restart the router, then try again." `other-net` "Choose another network" / `retry` "Try again" → 04 on the same network [R10] |
| 9 | 04 | fake: no NTP | 04x "Can't set the clock" "The frame can reach Wi-Fi but not the internet. Check that the internet works on another device." `retry` "Try again" → 04 on the same network [R10] |

end_state:
```
final_screen: 02 / 04 / 04x as above
wifi: not connected (04x: associated, not usable). Credentials not saved on 04x; saved only once an address is obtained and 04 succeeds [R10]
files_saved: none
toasts_errors: 02e, 04x screens. 04x Try again retries the same network (→ 04) [R10]
```

## F24 Synology other failures (06av, 06x, 06r, 06f, 06w, 06t self-signed)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 06a | link "smithphotos.example", `connect` | 06av: label/underline err; "That isn’t a Synology Photos share link. It looks like smithphotos.example.invalid/mo/sharing/ followed by a code." Text kept, nothing sent |
| 2 | 06c | fake: share code unknown/expired | 06x "Link doesn’t work" / "This share link doesn’t work" …"Nothing was saved."; `edit` → 06a (text kept); `skip` → 05 |
| 3 | 06c | fake: QuickConnect relay down | 06r "Can’t reach Synology" / "Synology’s relay isn’t answering"; `retry` → 06c; `skip` → 05; `edit` → 06a (link + masked password kept) [R1, R3] |
| 4 | 06c | fake: CA cert expired | 06f "Security check failed" / "The NAS certificate isn’t valid"; `back-sources` → 05; `retry` → 06c; `edit` → 06a (fields kept) [R3] |
| 5 | 06a/06c | fake: Wi-Fi down | 06w "No Wi-Fi" / "The frame isn’t connected to Wi-Fi" / "…What you typed is kept…"; `wifi` → 02 (setup) / 36 (Settings), success returns to 06a; `retry` → 06c |
| 6 | 06c | fake: self-signed cert | 06t "Is this your NAS?" 24-hex code; `trust` "Yes, it matches" → 06s (tls=pin); `no-match` → 06a "Not saved. Ask your helper to check the NAS." |

end_state:
```
final_screen: per row
wifi: unchanged (06w: not connected)
files_saved: none, except 06t trust → source + tls=pin + pin
toasts_errors: inline 06av help; failure screens
```

## F25 Sources problems, detail, remove (05b, 05m, 07c/07h/07l, 05e)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 05 | fake: smithphotos ca cert invalid | 05b: row "Problem" "Certificate isn't valid"; note "A source has a problem. Tap it to see what to do. Other sources still work." |
| 2 | 05b | tap `src[0]` | 07, Status "The NAS certificate isn't valid. Ask your helper to check the NAS." |
| 3 | 05 | fake: pin mismatch (tls=pin) tap row | 05m "Security check failed", both codes; `back-sources` → 05; `helper-changed` → 06t "Only continue if your helper read you this new code." |
| 4 | 07 | tap `remove` | 07c "Remove “smithphotos”?", `dlg.keep` unchecked |
| 5 | 07c | tap `dlg.cancel` / `back` | 07 |
| 6 | 07c | hold `dlg.remove` 2 s | source deleted → 05 (sources left) |
| 7 | 07l | only source: hold 2 s unchecked | 05e "No photo sources yet"; body says built-in default photos will be used; `continue` goes to 08; with no user photos the slideshow uses those defaults |
| 8 | 07c | `dlg.keep` checked + hold | "Kept photos (smithphotos)" row "On this frame · 1,284 photos" |

end_state:
```
final_screen: 05 / 05e
wifi: unchanged
files_saved: source removed from config (link, password, pin erased); cache deleted unless kept
toasts_errors: none
```

## F26 Preferences variants (08n, 38u, 38e, Skip) [38u/38e v6.9]
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 08 | tap `sleep.mode[1]` | 08n "Never: the screen stays on", Change disabled |
| 2 | 08n | tap `sleep.mode[0]` | 08, value restored, Change enabled |
| 3 | 08 | tap `sleep.change` | 38u "Step 3 of 3" "Night time", `done` |
| 4 | 38u | step off to equal on (7:00 AM) | 38e summary "Choose two different times" / "The screen can’t turn off and on at 7:00 AM. Until you change one, 10:00 PM – 7:00 AM stays saved."; `done` disabled |
| 5 | 38u | step to differ, tap `done` | 08 with choices kept |
| 6 | 08 | tap `skip` "Skip, use these" | 09; defaults written (38u choices included) |

end_state:
```
final_screen: 09
wifi: unchanged
files_saved: prefs incl. sleep.off/sleep.on/sleep.dark on 08 Continue/Skip
toasts_errors: 38e inline err summary
```

## F27 Slideshow interactions (20t, 20p, swipe, chips, night wake)
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 20 | tap `zone.centre` | 20t band: album, "July 2024 · Synology NAS", hint lines; 8 s |
| 2 | 20t | tap `tap.pause` | play icon "Play"; band hides after 8 s → 20p "Paused" 10 s |
| 3 | 20 | tap `zone.next` / `zone.prev` | next / previous photo (wraps); 20l "Loading" if not ready in 300 ms |
| 4 | 20 | fake: Wi-Fi lost | 20w "No Wi-Fi" chip shown while not connected; hides on reconnect [R11] |
| 5 | 20 | fake: source unreachable | 20s "Can’t reach Synology" shown while unreachable; hides when reachable [R11] |
| 6 | off | touch at night | 20d "The screen is off until 7:00 AM" / "It turns off again 5 minutes after the last touch." |

end_state:
```
final_screen: 20
wifi: per fake
files_saved: none
toasts_errors: room chips 20w/20s for as long as the condition lasts; the 10 s / at most once an hour rule applies only to "Can't show some photos" [R11]
```

## F28 Recovery via boot hold (T3) and previous version
| step | screen_id | input | expected |
|---|---|---|---|
| 1 | B1 | two fingers down | panel "Keep holding for recovery" + bar |
| 2 | B1 | hold 10 s | 11 |
| 3 | 11 | tap `rec.prev` "Go back to the previous version" | 11v "Go back to the previous version?" / "Use this if the frame stopped working after an update. Your photos, sources and settings stay." `prev.cancel` "Cancel" → 11 + `prev.hold` "Hold to go back" 2 s [R13] |
| 4 | 11v | hold `prev.hold` 2 s | boot_slot set to other slot, reboot |

end_state:
```
final_screen: B0 → 20 (other slot)
wifi: unchanged
files_saved: U-Boot env boot_slot only; config untouched
toasts_errors: none. 11v ids per [R13]; layout = 11's footer pattern, mockup pending in v6.9
```

## F29 Join the saved network that was picked
Two saved networks are up for choice. The stronger one is already associated. The user picks the other. The frame joins that one. The choice is `chosen=1` in `wifi.conf`, which `wpa-gen` emits as `priority=2`. Every saved network stays enabled. If the picked AP disappears, the frame moves to the other saved network. On the Wi-Fi list, a saved network that is not the connected one is tappable and shows a chevron. The tap joins with the stored credentials and does not open the password screen. The network the frame is already on is not a join.

| step | screen_id | input | expected |
|---|---|---|---|
| 1 | 04 | pick the saved network that is not the stronger AP | 04 connected to the network that was picked |

end_state:
```
final_screen: 04
wifi: the picked network; if that AP disappears, the other saved network
files_saved: both networks stay saved; neither is disabled
toasts_errors: none
```
