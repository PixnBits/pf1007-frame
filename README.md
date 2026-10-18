# pf1007-frame

UI for the PF1007 photo frame. Screens follow `src/layout.json` (Editorial, Slate & sky, spec v6.5). Night is the default theme. Day is the same layout with the day tokens. Boot screens B0, B1, and B2 stay on the night palette in both screenshot trees.

First-boot Wi-Fi, QuickConnect, and Google are the scripted fake in `backend/backend_fake.c`. `backend/backend_stub.c` returns "not implemented" for network calls and is compiled by `make test` but not linked into the frame binary. Photo bytes are real JPEG: libjpeg-turbo 3.2.0, vendored as a tarball under `third_party/libjpeg-turbo/`.

## Build

Host tools: gcc, make, cmake, python3, Pillow. SDL2 headers are not required on the host. nasm is not required (the native libjpeg build leaves SIMD off). Docker is used for the simulator image and for the armhf frame build. `pf1007-build:latest` has no CMake, so `make frame` builds `docker/frame.Dockerfile` on top of it and compiles the NEON static library inside that image. The simulator image does not install libjpeg. It installs CMake and builds the vendored tarball with that image's gcc into `out/libjpeg/sim`, then links that library. The host `out/libjpeg/native` library stays for tests and screenshots.

```sh
make test          # unit tests, then every --screen framebuffer against the screenshot renderer
make screenshots   # night out/screens and day out/screens-day, both orientations
make screens       # alias of screenshots
make diff          # pixel delta vs DESIGN_DIR (default ~/pf1007/design/first-boot-v6.6-full)
make sim-build     # SDL2 binary; native if pkg-config sdl2, else docker/sim.Dockerfile
make sim           # build and run the 1280x800 window
make frame         # static armhf out/frame/pf1007-ui, then sha256sum
make asan-test     # headless slideshow touches under ASan and UBSan
make fonts         # rebuild ui/fonts from the cached zips (lv_font_conv 1.5.3, offline)
```

`make test` prints `2388 tests, 0 failures`, then `match 53`.

`make diff` compares `out/screens` with the design directory and `out/screens-day` with `DESIGN_DIR/day/`. It lists `kit.png` and the other build-internal review renders (`-upper`, `-caps`, `-hold-bottom`, `-press-pipe`) as `skipped (review-only)`. Screenshot placeholders are the lossless PNGs in `DESIGN_DIR/placeholders/fit/`, pasted at the layout photo rect. A missing file fails `make screenshots`. Cache JPEGs for the device stay quality 90 (`pf1007-prescale --quality` overrides it) and already upright (EXIF orientation is applied at prescale; the decoder does not rotate). The live photograph interior is not compared to the design PNGs. See `docs/OPEN_QUESTIONS.md`.

A release hash is the sha256 of `out/frame/pf1007-ui` from `rm -rf out && make frame` only. A rebuild that keeps `out/` can link a stale object: the Makefile records header dependencies (`-MMD -MP`) after the first compile, and a published hash still has to come from a clean tree. `SOURCE_DATE_EPOCH` (the last commit time) fixes the libjpeg-turbo build stamp, and the link uses `--build-id=none` plus `-ffile-prefix-map` so two clean builds, including one from another directory, match.

`make frame` copies the OFL texts to `out/frame/share/doc/pf1007/fonts/`. The install path is `/usr/share/doc/pf1007/fonts/`. It also copies `assets/defaults/` (`*.land.jpg`, `*.port.jpg`, `*.json`) to `out/frame/share/pf1007/defaults/`. The install path is `/usr/share/pf1007/defaults/`. Four built-in photos install there (twelve files). Catalog order is alphabetical, so the first sample stays `barrel-cactus`. `tools/make_defaults.sh <originals-dir>` rebuilds those renditions at quality 90. The originals stay outside this repo. `pf1007-prescale` re-encodes RGB and does not copy APP1, so a rendition JPEG has no EXIF and no GPS. The sidecar keeps `datetime_original`, `orientation`, and the album name, which is the source directory's basename.

The simulator and the frame binary accept `--list-screens`, `--screen <name>`, and `--photo-dir <dir>` before they open a display or an input device. Names are Designer's landscape ids (`03-wifi-password`, `20t-tap-controls`, `31-settings-slideshow`). `03-wifi-password-upper` and `03-wifi-password-caps` are review aliases of the password screen. `--list-screens` prints the layout names and exits 0. An unknown name exits non-zero. `--screen` draws the same night picture as `make screenshots`: layout copy, the layout's selected option, the layout pressed key and preview bubble, and the built-in placeholder photos. It does not draw touch markers. Screen 10 uses the stand-in photo in `tests/assets/`. It does not read live prefs or a photo directory unless `--photo-dir` is also set. With `--photo-dir`, screens whose layout names a placeholder letter use that catalog instead.

The slideshow reads `pf1007-prescale` output (`<stem>.land.jpg`, `<stem>.port.jpg`, `<stem>.json`). The default directory is `/data/photos`. `/config` stays the small prefs and secrets store; renditions are bulk and do not sit beside mode-0600 secrets. A file named `photo_dir` in the config directory, one path on its first line, overrides the default. `--photo-dir` overrides that file. Precedence for a normal launch is CLI, then `photo_dir`, then `/data/photos`.

A normal launch (no `--screen`) opens 01-welcome until setup is finished. After setup, it opens the slideshow when the photo directory has renditions. When that directory has none, it plays the built-in defaults (`PF_DEFAULTS_DIR`, or `/usr/share/pf1007/defaults`). It opens 20e only when setup is finished and both directories have no renditions. While the defaults are on screen, inotify on the photo directory (close-write, move, create, delete) offers those renditions into the same slideshow. The sample stays up until the next photo change: the scheduled interval, a tap (right third advances, left third goes back), or a swipe. A finished sync does not change the photo, and the loop keeps sleeping until the interval remainder. If inotify cannot be opened, the directory is scanned on the next natural wake, not on a 1 s timer. The saved interval and caption mode stay. When the user directory later has no renditions, the next photo change returns to the defaults. `--screen 20e-no-photos-yet` still draws Designer's layout, including "No photos yet".

To run photos on a device, prescale on the desktop or on the device, copy the rendition directory, then start the frame with that directory:

```sh
pf1007-prescale <src-dir> <rendition-dir>
pf1007-ui --photo-dir <rendition-dir>
```

Or write the rendition path as the only line of `<config>/photo_dir` and start `pf1007-ui` with no photo flag. With setup finished and no renditions there, the frame plays `/usr/share/pf1007/defaults`. The frame binary's config directory is `/config`, or `--config-dir`, or `PF_CONFIG_DIR` when `--config-dir` is omitted. Building the prescaler on the device means compiling `photo/prescale_main.c` with the armhf toolchain against the armhf libjpeg. `make frame` does not install the prescaler. It does install the default renditions.

On the device the first LVGL frame is B0, the night mark the splash already drew. The fbdev driver is asked not to unblank, so that buffer is not cleared. Backlight stays at 40% until the UI is ready, then 70% through setup (including screen 11), then the light-sensor stub. A percent becomes a sysfs level by truncating (`percent * max / 100`). On a 10-step backlight, 40% is level 4 and the night stub's 35% is level 3. Each change logs `pf1007: backlight request <pct>% level <n>`. B1 ("Starting") is one second after the first frame. B2 ("Still starting", plus "This can take a minute after an update.") is 18 seconds of `CLOCK_BOOTTIME`. Two fingers anywhere on B0, B1, or B2 for 10 seconds, after a 150 ms debounce, open screen 11. Fingers already down at the start count. The splash stays up only while that hold runs, and never past 15 seconds. Three quick restarts also open screen 11 when `ui/upgrade_available` is missing or 0. Errors are printed to stderr. No error path writes text into the framebuffer.

While 01, 02, 02e, or 36 is showing, a passive scan starts at 01's first frame (and at 02 or 36 when boot lands there) and again 10 seconds after each pass finishes. Scan again, and one confirmation before 02e, are the active scans. A cache under two minutes old is shown at once with the "Still looking for networks" row until that visit's first pass finishes. A cache that is empty or at least two minutes old shows 02-wifi-list-looking until that pass ends, and Scan again stays grey until then. The rows on screen are still the layout sample. See `docs/OPEN_QUESTIONS.md`.

The frame loop waits on the touch fd, the power-key fd, a timerfd armed to the sooner of `lv_timer_handler()`'s deadline and the app deadlines, the photo worker's eventfd, and, while defaults are showing, the photo-directory inotify fd. The simulator waits on that same deadline, the worker fd, and the watch fd. SDL stays inside `lv_timer_handler()`.

Between photo changes the loop sleeps until the next deadline: the interval remainder, a caption end, or a status-chip end. Expired deadlines are cleared, so the timerfd is not left armed at 0. "Change photo every" is twelve steps: 5 s, 10 s, 30 s, 1 minute, 5 minutes, 15 minutes, 30 minutes, 1 hour, 3 hours, 6 hours, 12 hours, 1 day. The default stays 1 minute. A "Briefly" caption lasts min(8 s, interval − 2 s); an interval under 2 s shows none. Automatic advance never stops, except while the controls bar is up: the slideshow does not change photo then, and every hide restarts the full interval, including a hide that comes before the old deadline. Manual Next, Previous, and a swipe also restart the full interval, and the next automatic step continues forward from the photo on screen, including after Previous. Next on the last photo wraps to the first. Previous on the first wraps to the last; with a shuffle order, Previous walks the shown history and then wraps to the end of that order. A single playable photo stays put. The current order is the catalog until a shuffle order is installed. A centre tap that races a due interval opens the bar and does not change the photo. It cancels only an automatic decode; a manual step still lands, and the bar opens over the new photo. While the bar is up that deferred change does not fire. A side tap or swipe during a decode is held as one step: the same direction adds nothing, the other direction replaces it, and the step runs when that decode lands. A centre tap clears the held step. A press held across a due tick makes that tap the only change, and the full interval restarts from finger-up. The Wi-Fi, sync, and sample chips (20w, 20s, 20x) keep their own 10 s windows across a photo change. Pause (20p) is a mode, not a 10 s chip. The next and previous renditions are requested in the same turn as the commit, so a 5 s interval can already be decoded before it is due. A live rendition is contain-fit and centred on the screen, with a black letterbox. A screenshot placeholder that is already the element size stays on that element's rect. The live caption is the sidecar album and the month-year from `datetime_original`. If both are empty the caption is omitted, including the layout string "Lake Tahoe July 2024". The decoder scratch buffer is freed before the worker wakes. Steady state is the three decode slots plus the shown copy, 4 × 1280×800×4 = 16000 KiB. A headless `pf1007-test` run measured VmRSS 9764 kB before the slideshow opened, 29200 kB with the scratch released (19436 kB above the pre-open baseline), and 3908 kB after close.

Remove, Reset, and Turn off arm on finger-down and fire only when the hold completes (2 s, 3 s, and 2 s). A tap shows "Keep holding…" and does not run the action. The simulator uses the same press-and-hold. On the slideshow, two fingers held for 3 s paint the Settings panel and fill, then open screen 30. Keyboard characters commit on finger-down. Shift, double-tap caps, and `#+=` change the key faces. On the symbols layer both `abc` keys return to letters.

The simulator keeps config under `out/sim-config`. The frame binary uses `/config`, or `--config-dir`, or `PF_CONFIG_DIR` when `--config-dir` is omitted. A successful connect password in the fake backend is `home-wifi!`. `wrong-password` (and anything shorter than 8 characters) is rejected. A Synology id of `unreachable`, `selfsigned`, or `mismatch` takes those branches. Password `bad-login` fails authentication.

`tools/gen_test_photos.py` writes synthetic JPEGs under `out/test-photos/` at build time (not committed). `pf1007-prescale <src_dir> <out_dir>` writes a landscape rendition, a portrait rendition, and a JSON sidecar per JPEG.

## Layout

| Path | Role |
|---|---|
| `src/layout.json` | Coordinates. `tools/gen_layout.py` writes `ui/layout_gen.c` |
| `ui/` | Theme, fonts, icons, layout renderer, screen flow, component kit |
| `photo/` | EXIF, JPEG decode, pre-scaler, worker thread, slideshow policy |
| `backend/` | `backend.h`, scripted fake, not-implemented stub, config-backed store |
| `config/` | Atomic replace: temp file in the same directory, fsync, rename, fsync the directory. Secrets are created with `open(O_CREAT\|O_EXCL, 0600)` |
| `input/` | Raw touch to panel to logical, ABS_MT parser, two-finger hold, power-key classes |
| `platform/` | Headless PNG renderer, SDL simulator, fbdev main, backlight, boot splash, light stub |
| `third_party/lvgl` | LVGL v9.6.0, subset recorded in `third_party/LOCK` |
| `third_party/fonts` | OFL texts. The variable fonts stay in the font cache |
| `third_party/libjpeg-turbo` | Vendored 3.2.0 tarball. Recorded in `third_party/LOCK` |
| `lv_conf.h` | Shared. `PF_TARGET_SIM` and `PF_TARGET_FRAME` turn drivers on |

## Decisions

- Logical UI on the device is 1280×800. The panel is 800×1280 XRGB8888. `LV_DISPLAY_ROTATION_270` matches SPEC §4.2 (`lx = py`, `ly = 799 - px`). Designer confirmed that constant.
- Literata 3.103 and Source Sans 3 3.052R are instances of the pinned variable fonts with no hint tables (`opsz` = 0.75 × px at wght 400; Source Sans wght 400, 500, and 600). `lv_font_conv` is passed `--autohint-strong` so the raster uses FreeType's normal autohinter, the same one the design uses. Kerning is on. `ui/type.c` keeps the advance and the kern in 1/16 px and rounds once, when the glyph is placed. Literata `T`+`h` is U+E000. Source Sans `f`+`f` is U+E001 and `f`+`t` is U+E002, both taken from GSUB `liga`. LVGL is not patched.
- The frame reads `silead_ts` itself (ABS_MT protocol B, 4 slots). LVGL's pointer is the primary contact, in panel coordinates. The gesture layer uses the spec map `tx * 800 / 640`, `ty * 1280 / 960`.
- Slideshow taps are thirds of the logical view: left previous, centre the 8 s controls bar, right next. With the bar up, the photo area above it uses the same thirds. Those three zones have no drawable style in any state. A press does not paint, flush, or invalidate. The photo change on finger-up is the only feedback. The 400 ms gap drops a second zone tap; it does not delay the first. `PF_TRACE=1` (read once at startup) prints `pftrace <ms> <event> k=v` lines on stderr. Unset, that path is one branch and does not read the clock. See `docs/LATENCY.md`.
- Power key: the device named `axp20x-pek`. Short is a release under 1 s (blank / unblank). 1 s to 1.5 s is a dead band. Long fires at 1.5 s while the key is still down and opens screen 12.
- Text is placed from the layout anchor: `label_y = at_y - (line_height - base_line)`, left / centre / right from the one-round width in `ui/type.c`. Glyphs are drawn in one pass after the widgets.
- Screenshots are a memory display plus a tiny PNG writer (zlib stored blocks). They paste `placeholders/fit/*.png` with no JPEG step. The frame and the simulator still embed the prescaled placeholder JPEGs for `--screen` on a device that has no design tree. They do not need SDL.
- Build and tests never open `/dev/input`, a backlight sysfs node, or a block device. The sysfs backlight tests use a temp directory.
