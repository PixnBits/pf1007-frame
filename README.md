# pf1007-frame

UI for the PF1007 photo frame. Screens follow `src/layout.json` (Editorial, Slate & sky, spec v6.3.1). Night is the default theme. Day is the same layout with the day tokens.

First-boot Wi-Fi, QuickConnect, and Google are the scripted fake in `backend/backend_fake.c`. `backend/backend_stub.c` returns "not implemented" for network calls and is compiled by `make test` but not linked into the frame binary. Photo bytes are real JPEG: libjpeg-turbo 3.2.0, vendored as a tarball under `third_party/libjpeg-turbo/`.

## Build

Host tools: gcc, make, cmake, python3, Pillow. SDL2 headers are not required on the host. nasm is not required (the native libjpeg build leaves SIMD off). Docker is used for the simulator image and for the armhf frame build. `pf1007-build:latest` has no CMake, so `make frame` builds `docker/frame.Dockerfile` on top of it and compiles the NEON static library inside that image. The simulator image does not install libjpeg. It installs CMake and builds the vendored tarball with that image's gcc into `out/libjpeg/sim`, then links that library. The host `out/libjpeg/native` library stays for tests and screenshots.

```sh
make test          # unit tests, then every --screen framebuffer against the screenshot renderer
make screenshots   # night out/screens and day out/screens-day, both orientations
make diff          # pixel delta vs DESIGN_DIR (default ~/pf1007/design/first-boot-v6.3.1)
make sim-build     # SDL2 binary; native if pkg-config sdl2, else docker/sim.Dockerfile
make sim           # build and run the 1280x800 window
make frame         # static armhf out/frame/pf1007-ui, then sha256sum
make fonts         # rebuild ui/fonts from the cached zips (needs network for npx)
```

`make test` prints `1176 tests, 0 failures`, then `match 46`.

`make diff` compares `out/screens` with the design directory and `out/screens-day` with `DESIGN_DIR/day/`. It skips `03-wifi-password-upper.png` and `03-wifi-password-caps.png` (night review renders, no design reference). Cache JPEGs are quality 90 (`pf1007-prescale --quality` overrides it) and already upright (EXIF orientation is applied at prescale; the decoder does not rotate). The photograph interior still will not match the design PNGs. See `docs/OPEN_QUESTIONS.md`.

`make frame` copies the OFL texts to `out/frame/share/doc/pf1007/fonts/`. The install path is `/usr/share/doc/pf1007/fonts/`.

The simulator and the frame binary accept `--list-screens`, `--screen <name>`, and `--photo-dir <dir>` before they open a display or an input device. Names are Designer's landscape ids (`03-wifi-password`, `20t-tap-controls`, `31-settings-slideshow`). `03-wifi-password-upper` and `03-wifi-password-caps` are review aliases of the password screen. `--list-screens` prints the layout names and exits 0. An unknown name exits non-zero. `--screen` draws the same night picture as `make screenshots`: layout copy, the layout's selected option, the layout pressed key and preview bubble, and the built-in placeholder photos. It does not draw touch markers. Screen 10 uses the stand-in photo in `tests/assets/`. It does not read live prefs or a photo directory unless `--photo-dir` is also set. With `--photo-dir`, screens whose layout names a placeholder letter use that catalog instead.

The slideshow reads `pf1007-prescale` output (`<stem>.land.jpg`, `<stem>.port.jpg`, `<stem>.json`). The default directory is `/data/photos`. `/config` stays the small prefs and secrets store; renditions are bulk and do not sit beside mode-0600 secrets. A file named `photo_dir` in the config directory, one path on its first line, overrides the default. `--photo-dir` overrides that file. Precedence for a normal launch is CLI, then `photo_dir`, then `/data/photos`.

A normal launch (no `--screen`) opens the slideshow when setup is finished and that directory has renditions, opens 20e when setup is finished and it does not, and opens 01-welcome otherwise.

To run photos on a device, prescale on the desktop or on the device, copy the rendition directory, then start the frame with that directory:

```sh
pf1007-prescale <src-dir> <rendition-dir>
pf1007-ui --photo-dir <rendition-dir>
```

Or write the rendition path as the only line of `<config>/photo_dir` and start `pf1007-ui` with no photo flag. The frame binary's config directory is `/config`, or `--config-dir`, or `PF_CONFIG_DIR` when `--config-dir` is omitted. Building the prescaler on the device means compiling `photo/prescale_main.c` with the armhf toolchain against the armhf libjpeg. `make frame` does not install it.

The frame loop waits on the touch fd, the power-key fd, a timerfd armed to the sooner of `lv_timer_handler()`'s deadline and the app deadlines, and the photo worker's eventfd. The simulator waits on that same deadline and the worker fd. SDL stays inside `lv_timer_handler()`.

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
| `platform/` | Headless PNG renderer, SDL simulator, fbdev main, backlight |
| `third_party/lvgl` | LVGL v9.6.0, subset recorded in `third_party/LOCK` |
| `third_party/fonts` | OFL texts and the static TTFs |
| `third_party/libjpeg-turbo` | Vendored 3.2.0 tarball. Recorded in `third_party/LOCK` |
| `lv_conf.h` | Shared. `PF_TARGET_SIM` and `PF_TARGET_FRAME` turn drivers on |

## Decisions

- Logical UI on the device is 1280×800. The panel is 800×1280 XRGB8888. `LV_DISPLAY_ROTATION_270` matches SPEC §4.2 (`lx = py`, `ly = 799 - px`). Designer confirmed that constant.
- Title 56 px is the Literata 36 pt static cut. Display 80 px stays on the 72 pt cut. Kerning is on. `ui/type.c` keeps the advance and the kern in 1/16 px and rounds once, when the glyph is placed. LVGL is not patched.
- The frame reads `silead_ts` itself (ABS_MT protocol B, 4 slots). LVGL's pointer is the primary contact, in panel coordinates. The gesture layer uses the spec map `tx * 800 / 640`, `ty * 1280 / 960`.
- Slideshow taps are thirds of the logical view: left previous, centre the 8 s controls bar, right next. With the bar up, the photo area above it uses the same thirds.
- Power key: the device named `axp20x-pek`. Short is a release under 1 s (blank / unblank). 1 s to 1.5 s is a dead band. Long fires at 1.5 s while the key is still down and opens screen 12.
- Text is placed from the layout anchor: `label_y = at_y - (line_height - base_line)`, left / centre / right from the one-round width in `ui/type.c`. Glyphs are drawn in one pass after the widgets.
- Screenshots are a memory display plus a tiny PNG writer (zlib stored blocks). Placeholder photos are the prescaled JPEGs embedded in the binary, so `--screen` matches on a device that has no `out/screen-photos`. They do not need SDL.
- Build and tests never open `/dev/input`, a backlight sysfs node, or a block device. The sysfs backlight tests use a temp directory.
