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
- HTTP `Date` is only parsed after a verified handshake. `dial()` still returns `PF_HTTP_CLOCK` when the clock is before the build instant, so a 1970 clock cannot be set from `Date`. One IMF-fixdate uses `pf_time_apply_sample` (same policy, `pf1007-timeset`, pending). It does not confirm itself and does not raise the floor. The follow-up moves SNTP out of the fetcher, so a Date is applied whenever the verified response has one.
- While the clock is not ready, or the pass is `no_resolver` or `clock_closed`, wait 3 s plus 0–4 s jitter. Otherwise `refresh_s` plus 0–60 s. Sleep in 200 ms slices, return early when the link comes up, and honor cancel. No busy loop.

## Follow-up: clock runner is not the photo fetcher

A frame with only bundled photos never had `secrets/synology.conf`. The fetcher thread treated that as `need_config` and never reached SNTP, so the clock stayed at 1970.

- Keep the validity rule above. Do not add a 1970-01-01 00:05 cutoff or a 2020 cutoff. `test_clock_rejects_pre2020_window` pins that `1970-01-01T00:10:00Z` and `2019-06-01T00:00:00Z` are rejected by `pf_time_policy` and by the SNTP and `pf_time_apply_sample` paths. No step, clock not ready.
- SNTP (configured names, otherwise the pool, then the gateway pair) is still the only way off 1970. HTTP `Date` stays verified-HTTPS-only and still uses `pf_time_apply_sample`. The fetcher does not query SNTP, so it does not skip `Date` because of an SNTP result. The handshake still does not open while the clock is before the build instant.
- `src/net/timesync.c` is the only clock-sync runner. `platform/fbdev_main.c` starts it beside the fetcher and joins it on every path that joins the fetcher. Start is idempotent. Stop joins. Cancel is checked. The wait is 200 ms slices. Link-down or a clock that is not ready waits 3 s plus 0–4 s and returns early when `pf_net_link_up` goes from down to up. A pass that leaves the clock ready waits 900 s plus 0–60 s.
- Hosts: `<config>/ntp.conf` when it is a regular mode-0600 file owned by this uid and has `ntp` lines. Optional `ntp_port` (1–65535). If that file has no host, `ntp=` lines from `secrets/synology.conf` are used when that file passes the same mode and owner checks. Otherwise the pool, then the gateway. `synology.conf` is not required. A bad file is not read. The runner wipes a buffer that might have held a share password. It does not use `allow_public_resolver`. Under `PF_TEST` the resolv path is the net hook, and a null hook does not open the host resolv file.
- uid 0 does not start the runner (`pf_timesync_allowed`). `CAP_SYS_TIME` stays on `pf1007-timeset`. `clock_settime` stays in `src/net/timeset_main.c`.
- The fetcher, when the clock is not ready, returns `clock_closed` without a socket and waits the short retry. That wait also ends when the clock becomes ready. Flow tests do not start the runner. They drive the clock with `pf_clock_test_hooks`. A runner there would read the host resolver.
- Lesson for the next session: `~/.grok/lessons/pf1007-frame/clock-runner.md`. Mock DNS drops loopback answers for `pool.ntp.org`. Host tests use `*.test.local` or the gateway pair. Do not start this runner from `tests/flow_run.c`.

## Tests

- Asan: every screen, both portraits, settings pages 0 and 1. A layout value may only sit beside the label that owns it.
- Unit: Berlin winter and summer, New York winter and summer, Honolulu in summer, an unknown zone, route fixtures, IMF-fixdate, NTP after the resolver appears, gateway NTP, Date fallback, samples outside the floor and the horizon, short retry then the 900 s cadence. No minute sleeps.
- `test_clock_rejects_pre2020_window`. `test_clock_without_synology` (no share file, route appears, mock SNTP steps the clock, no HTTPS, one runner). `test_clock_one_sntp_with_synology` (one SNTP pass, three queries, fetcher adds none). Denied `clock_settime` stays on the runner. No minute sleeps.
