# Clock format (Settings 30)

## Goal

Replace Settings page-2 rows "12-hour" / "24-hour" with one Shuffle-style "Clock format" row (`12hr` | `24hr`). Storage stays `time.txt` `format=12h|24h` (12h default). A change is wrong if it adds a config.json key, always-writes on re-tap, or grows `known-failing.txt` / `visual-diff-allow.txt`.

## Decisions

- Keep `time.txt` via `load_time_file` / `save_time_file` / `g_format_24`. No new key, no migration.
- Landscape page 2 still borrows page-1 slots for About / Restart / Time zone. Clock format is new `clockfmt[]` options at the old 12-hour row (set.screen y). Hide `set.rotation*` and the set.screen chrome (label/value/chev/hit/rule) on landscape page 2. Pager stays "2 of 2".
- Portrait: add Time zone (`set.timezone`) and Clock format after Restart or reset (9 rows). Notes move down to the mockup y (1129 / 1174).
- Options reuse Shuffle: `clockfmt[0]`/`clockfmt[1]`, 120×96, right-anchored, `target=option`, bar under selected, `option_on` + `LV_STATE_CHECKED` on the selected hit. Label is not a hit.
- `set_format` writes only when the value changes.
- Shared formatter `pf_clock_fmt` / `pf_clock_fmt_mins` in `ui/clock_fmt.{h,c}`. Route `clock_hm` and About last-sync time through it.
- No audio.present / Sounds row in this repo. Skip §6 audio pagination.

## Units

### U1. Formatter
`ui/clock_fmt.h`, `ui/clock_fmt.c`; wire into `ui/app.c`; unit tests in `tests/test_task2.c`.

### U2. Layout
`src/layout.json` 30-settings landscape + portrait; regenerate `ui/layout_gen.c`.

### U3. Live Settings
Hide/show, taps, `live_option("clockfmt")`, skip-write, `set.timezone` on portrait. Dev-hook fallbacks `timefmt[N]` → `clockfmt[N]`.

### U4. Tests and copy
`tests/test_live_text.c` rows + taps; `flow_run.c` / `flow_parse.c` / `FLOWS.md` / frame F19 names.

## Tests

- Formatter: 00:00, 12:00, 19:14, 07:00 in both formats.
- Landscape page 2: 4 rows About, Restart, Time zone, Clock format; "2 of 2"; no "12-hour"/"24-hour".
- Portrait: 9 rows ending Time zone, Clock format.
- Tap 24hr → `format=24h`; tap 12hr → `format=12h`; re-tap selected → bytes unchanged and same inode, `st_mtim`, and `st_ctim`; tap label → no write; missing `time.txt` → 12hr selected (`clockfmt[0]` checked).
- Landscape page 1, live and pinned: every `clockfmt*` hidden, exactly Photo sources, Wi-Fi, Slideshow, Screen & colors, Rotation. Screenshot predicate `pf_shot_hides` hides them on the landscape layout (day and night share it) and keeps them on portrait.
- After a 24hr tap, 33 `sleep.value` is `22:00 – 07:00` on the next read; 12h is `10:00 PM – 7:00 AM`.
