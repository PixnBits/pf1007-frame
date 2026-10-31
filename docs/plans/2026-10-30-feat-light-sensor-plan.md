# Ambient light sensor for Auto brightness

## Goal

Auto brightness (pref 0) follows the measured LRADC sensor. Low, Medium, and High stay fixed. Host, sim, screenshots, and tests keep the fake. Blank and night-off are unchanged.

## Decisions

- Discover by the `name` file `pf1007-lradc-light` under an injectable sysfs root. Never open `iio:deviceN` by a fixed index.
- Read `in_voltage0_raw` with `open`/`read`/`close` and `O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK`. `O_NOFOLLOW` applies to the final component, so a symlink value or name is rejected. An `iio:deviceN` directory symlink is the normal sysfs layout and stays reachable. `O_NONBLOCK` keeps a fifo from stalling the UI pump. Values outside 0..63, or a non-integer, are no reading.
- Day curve, integer and monotonic: `<= 7` → 50%, `42` → 70%, `>= 51` → 100%. Pieces `50 + (raw-7)*20/35` and `70 + (raw-42)*30/9`. Night clamp stays 8..35. No reading stays 35% night / 80% day.
- Sample from `pf_app_idle` about once a second (caller clock). Median of the last 5 good samples, then an EMA of 1/4 on that raw value. Publish a new percent only when it differs by 4 points or more. One failed read keeps the published percent. Five failed reads in a row publish the no-reading percent.
- Do not put that sample on `pf_app_next_ms`. Frame and sim already cap poll at 1 s. A light deadline shorter than 1000 ms keeps `pf_app_test_quiet` false and the asan pump never settles.
- Fixed levels, sensor ignored: Low 40%, Medium 70%, High 90% (F16). Any other pref is Auto.
- `PF_TARGET_FRAME` constructs `pf_light_sysfs(NULL)`. Every other build constructs `pf_light_fake`.

## Out of scope

Privileged helpers, device scripts, writes to the sensor, blank/night-off, and theme hysteresis.

## Tests

Sysfs name scan (wrong name, two devices, missing, garbage, out of range, symlink rejected). Curve points 5, 42, 51, 63. Median drops one spike. Deadband holds a 3-point step. Auto versus 40/70/90.
