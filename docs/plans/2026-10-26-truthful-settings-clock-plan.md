# Truthful settings values and the boot clock

## Goal

Settings page 2 shows the 12-hour and 24-hour choice, About shows last sync in the frame zone, and the clock is stepped when the network comes up instead of waiting 900 s after a pre-DHCP failure.

A change is wrong if it adds a 2020 cutoff beside the build-instant floor, calls `clock_settime` outside `pf1007-timeset`, weakens TLS, edits an installed device script, or reads the host route table from a test.

## Decisions

- Page 2: the selected format row shows `On`. The other row is an empty string so the layout value does not remain.
- `time.txt` is re-read when its bytes change. Same-length `12h` and `24h` must not stick in the cache.
- Zones are an in-repo table for the zones the UI offers, with EU and US DST. No zoneinfo and no `tzset` of the file token. An unknown zone is UTC and the About line says `UTC`. `Etc/UTC` is a known zone and does not add that suffix. 12-hour and 24-hour follow `g_format_24`.
- Keep `PF_SOURCE_DATE_EPOCH`, the saved floor, `PF_TIME_SLACK` (300), and `PF_TIME_HORIZON` (build + 20 years). Do not add 1970-01-01 00:05 or 2020.
- Link-up is a nameserver line or a default route. Under `PF_TEST` those paths come from a hook and default to nothing, so tests do not open the host files.
- SNTP stays on the configured hosts, or the pool when none are configured. If that does not step the clock, query the gateway IPv4 twice (the two samples must still agree). A dotted IPv4 skips DNS.
- HTTP `Date` is only parsed after a verified handshake. `dial()` still returns `PF_HTTP_CLOCK` when the clock is before the build instant, so a 1970 clock cannot be set from `Date`. One IMF-fixdate uses `pf_time_apply_sample` (same policy, `pf1007-timeset`, pending). It does not confirm itself and does not raise the floor. It runs only when SNTP did not return ok or unchanged.
- While the clock is not ready, or the pass is `no_resolver` or `clock_closed`, wait 3 s plus 0–4 s jitter. Otherwise `refresh_s` plus 0–60 s. Sleep in 200 ms slices, return early when the link comes up, and honor cancel. No busy loop.

## Tests

- Asan: every screen, both portraits, settings pages 0 and 1. A layout value may only sit beside the label that owns it.
- Unit: Berlin winter and summer, New York winter and summer, Honolulu in summer, an unknown zone, route fixtures, IMF-fixdate, NTP after the resolver appears, gateway NTP, Date fallback, samples outside the floor and the horizon, short retry then the 900 s cadence. No minute sleeps.
