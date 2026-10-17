# pf1007-frame

First-boot UI for the PF1007 photo frame. Screens follow `src/layout.json` (Editorial, Slate & sky, spec v5). Night is the default theme. Day is the same layout with the day tokens.

Real Wi-Fi, QuickConnect, Google, photo decode, slideshow, signing, and boot are not in this tree. The simulator and the frame binary use `backend/backend_fake.c`. `backend/backend_stub.c` returns "not implemented" for network calls and is compiled by `make test` but not linked into the frame binary.

## Build

Host tools: gcc, make, python3, Pillow. SDL2 headers are not required on the host. Docker is used for the simulator image and for the armhf frame build (`pf1007-build:latest`).

```sh
make test          # config, input mapping, fake backend
make screenshots   # out/screens/1280x800 and out/screens/800x1280
make diff          # pixel delta vs DESIGN_DIR (default ~/pf1007/design/first-boot)
make sim-build     # SDL2 binary; native if pkg-config sdl2, else docker/sim.Dockerfile
make sim           # build and run the 1280x800 window
make frame         # static armhf out/frame/pf1007-ui, then sha256sum
make fonts         # rebuild ui/fonts from the cached zips (needs network for npx)
```

`make test` prints a line like `87 tests, 0 failures`.

The simulator keeps config under `out/sim-config`. The frame binary uses `/config`, or `--config-dir`, or `PF_CONFIG_DIR` when `--config-dir` is omitted. A successful connect password in the fake backend is `home-wifi!`. `wrong-password` (and anything shorter than 8 characters) is rejected. A Synology id of `unreachable`, `selfsigned`, or `mismatch` takes those branches. Password `bad-login` fails authentication.

## Layout

| Path | Role |
|---|---|
| `src/layout.json` | Coordinates. `tools/gen_layout.py` writes `ui/layout_gen.c` |
| `ui/` | Theme, fonts, icons, layout renderer, screen flow, component kit |
| `backend/` | `backend.h`, scripted fake, not-implemented stub, config-backed store |
| `config/` | Atomic replace: temp file in the same directory, fsync, rename, fsync the directory. Secrets are created with `open(O_CREAT\|O_EXCL, 0600)` |
| `input/` | Raw touch to panel to logical, evdev name scan, two-finger hold, power-key classes |
| `platform/` | Headless PNG renderer, SDL simulator, fbdev main |
| `third_party/lvgl` | LVGL v9.6.0, subset recorded in `third_party/LOCK` |
| `third_party/fonts` | OFL texts and the static TTFs |
| `lv_conf.h` | Shared. `PF_TARGET_SIM` and `PF_TARGET_FRAME` turn drivers on |

## Decisions

- Logical UI on the device is 1280×800. The panel is 800×1280 XRGB8888. `LV_DISPLAY_ROTATION_270` is the rotation that matches SPEC §4.2 (`lx = py`, `ly = 799 - px`). See `docs/OPEN_QUESTIONS.md`.
- Touch calibration passed to LVGL is 0..639 by 0..959. The unit test checks the spec's integer map `tx * 800 / 640`, `ty * 1280 / 960`.
- Power key: the device named `axp20x-pek`. Short is a release under 1 s (blank flag). 1 s to 1.5 s is a dead band. Long fires at 1.5 s while the key is still down and opens screen 12.
- Text is placed from the layout anchor: `label_y = at_y - (line_height - base_line)`, left / centre / right from `lv_text_get_size`. Labels are siblings of buttons, not children.
- Screenshots are a memory display plus a tiny PNG writer (zlib stored blocks). They do not need the design directory or SDL.
