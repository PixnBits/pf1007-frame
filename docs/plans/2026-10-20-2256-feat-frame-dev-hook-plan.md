# frame-dev hook

## Goal

`make frame-dev` builds `out/frame-dev/pf1007-ui`: the real frame platform (fb, touch, wpa) with the same armhf static toolchain and `pf1007-frame-build` image as `make frame`, plus the dev-hook socket.

The change is wrong if `make frame` output differs from the previous `out/frame/pf1007-ui` and `out/frame/lib/pf1007/pf1007-timeset`, if hook objects or the hook binary land outside `out/frame-dev/`, if the install manifest or SD image lists frame-dev, if `make test` results change, or if the simulator's hook behavior changes.

## Decisions

- The socket server stays in `platform/dev_hook.c`. `platform/dev_hook_ui.c` is the shared opener both platforms call: LVGL pointer, text, power key, `pf_dev_hook_start`, pump. It `#error`s without `-DPF_DEV_HOOK` and is not in `FRAME_SRCS`.
- Simulator directory setup stays in `platform/sim_sdl.c` (`PF_RUN_DIR` or `out/sim-run`). It calls `pf_dev_hook_ui_open`.
- Frame-dev calls `pf_dev_hook_ui_prepare` then `pf_dev_hook_ui_open_prepared` from `platform/fbdev_main.c` only under `#ifdef PF_DEV_HOOK`. Unset `PF_RUN_DIR` becomes `/tmp/pf1007-run`, created mode 0700 if missing. A set `PF_RUN_DIR` is created the same way when missing. Ready, heartbeat, and the wpa client directory follow that variable.
- `tap` stays logical 1280×800. The frame display is `LV_DISPLAY_ROTATION_270` and LVGL rotates the pointer the read callback returns. The frame opener feeds `pf_lvgl_rot270_pixel` (the inverse already round-tripped in `tests/test_main.c`). Rotation 0, which the simulator uses, passes the point through. The frame hook indev is `LV_INDEV_MODE_EVENT` so it does not poll every 33 ms. The simulator indev stays on the timer, and its pixel function is the old sequence.
- Objects: `out/frame-dev/obj/`. Binary: `out/frame-dev/pf1007-ui`. `make frame` rules and flags stay as they are. `-DPF_DEV_HOOK` is only on the frame-dev compile.
- `tests/check_frame_hook.sh` via `make frame-hook-check`: `out/frame/pf1007-ui` has no `pf_dev_hook` symbol and no `dev-hook.sock` string; `out/frame-dev/pf1007-ui` has both. Hook objects must not appear under `out/obj/frame`.

## Out of scope

Flashing, adb, fastboot, sunxi-fel, block devices, `<pf1007-workspace>`, commits, and pushes.
