# Auto colors (sunrise / sunset)

## Goal

Screens 33 and 08 gain a fourth Colors choice, Auto, which follows sunrise and sunset. Stored prefs stay key=value ints. Room keeps today's behavior. Brightness, the night schedule, dark-off, and quiet hours do not read sun times.

## Decisions

- Stored theme: 0 Room (today's sensor "Auto", UI label "Room"), 1 Day, 2 Night, 3 Auto (sun). Missing or any value outside 0..3 reads as 0. `pf_store_prefs_get` clamps in memory and does not write. An existing `theme=0` or a missing key stays byte-identical until the user taps Auto.
- Slots on 33 and 08 are Auto, Room, Day, Night and store 3, 0, 1, 2. A tap applies that palette at once. Screen 08 preselects Auto only while setup is unfinished, the stored theme is still 0, and this process has not tapped a Colors option. Continue on 08 writes 3 in that case. The on-disk default remains 0.
- Screen 30's value words are Auto / Room light / Day / Night, plus the existing ", off at night" when dark-off is on.
- NOAA Solar Calculator, zenith 90.833, four iterations, events for UTC dates today-1..today+2, rounded to the minute (30 s up). Palette is the latest event at or before now. The next switch is the first event after now. No event within 24 h either side, kind none, or an unknown zone: local Day 07:00, Night 19:00, with the matching sentence.
- The zone table is compiled in from `data/tz-locations.csv`. Nothing in the frame image ships the CSV.
- Clock trust is a per-process atomic set on the first successful SNTP apply (`PF_SNTP_OK` or `PF_SNTP_UNCHANGED`). RTC alone is not trust. `fault clock not_set` makes Auto look untrusted without clearing the atomic. Untrusted Auto does no sun math and no deadline, shows "Waits for the clock to be set", and uses Day. This tree has no sensor Day/Night palette decision.
- Recompute when the clock becomes trusted or untrusted, the zone changes, local midnight passes, the wall clock steps more than 5 minutes against the monotonic clock, or the screen resumes. One future deadline in `pf_app_next_ms`. No deadline unless theme is 3, the clock is trusted, and the switch is still ahead, so a settled slideshow stays quiet.
- Apply a later automatic switch immediately on the slideshow, after 30 s with no touch in Setup or Settings, and on the next render while the screen is off. The line on screen stays with the palette that is actually showing. That wait is only for a sunrise or sunset while the effective theme stays Auto. Entering the 08 Auto preview, a Colors tap, or any other change of effective theme applies the line and palette on that sync. Leaving 08 without a tap still restores Room at once. A time-zone change applies the new line and palette on the next render.
- Tapping a Colors choice does not rewrite prefs.txt when the stored theme is already that value. On the 08 preview the file still says 0 while Auto is shown, so tapping Auto writes 3 and tapping Room does not.
- An SNTP reply with leap indicator 3 (clock not synchronised) is a failed sample. No step and no trust. Indicators 0, 1, and 2 stay valid.
- `g_night` is the palette. `g_bright_night` feeds the brightness clamp. Theme 3 keeps the day curve. Themes 0, 1, and 2 keep today's coupling (Room night, Day day, Night night).

## Out of scope

Custom coordinates, twilight offsets, fades, and any change to brightness Auto, screen 38, dark-off, or quiet hours. No third-party code, no network, no init scripts.

## Tests

Every sun-test-vectors row (palette, next switch within a minute, both sub-lines). All 419 table rows, the 10 offered zones, and Etc/UTC plus an unknown zone. Untrusted Auto does not arm a switch. Taps write 3/0/1/2 and repaint immediately. Stored 0 and a missing key are not rewritten. Screen 08 writes 3. Screen 30 strings. The widest sub-line for the 10 offered zones fits the slot. First paint of 08 with a trusted clock shows Auto's sun line and palette with no idle wait (`test_08_auto_preview_immediate`). A zone change updates that line on the next render (`test_auto_zone_change_immediate`). Re-tapping the stored choice does not rewrite prefs (`test_colors_same_pick_no_write`). Leap indicator 3 fails the sample (`test_sntp_rejects_li_alarm`).
