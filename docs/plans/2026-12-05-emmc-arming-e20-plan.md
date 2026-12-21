# eMMC arming from the packed image (E-20)

## Goal

Arming and the install path succeed from the packed initramfs and SD p1 only. No gate, pin, record, or proof is weakened. The boot0 pin stays `5ec2cdd96ca54378f55a161a6a59626de926ee8dcec18c565162c4b8490a3f6b`.

## Wrong if

A `$ROOT` fallback remains on the production config path. Runtime installer code calls `python3`. The pin, boot0 mode, or proof changes. `fw_setenv` / `saveenv` / `pf_emmc_boot0` assignment appears. A block device, eMMC, card, or frame is written. `image/initramfs/init` or `mkrd-blind.sh` is edited. The change is committed.

## Decisions

- Pack `sd-fw_env.config` at `/usr/lib/pf1007/installer/lib/sd-fw_env.config`. Production `pf_emmc_boot0_env_cfg` uses `$PF_LIB` only and fails closed. Test mode still honors `PF_SD_FW_ENV_CONFIG`.
- Replace the four runtime `python3` bodies with POSIX sh plus applets enabled in `image/initramfs/busybox.config` (`crc32`, `od`, `awk`, `xxd`, `dd`, `cmp`). Outputs stay byte-identical to the Python blobs. Function name `pf_emmc_boot0_env_py` stays so existing stubs keep working. Record-parse anchors stay in the shell so the installer mutations still delete the checks.
- `image/pack-boot.sh` stages `p1/VERSION` (`PF_VERSION` plus a newline), `p1/u-boot-emmc.bin` (the built binary, must match the pin), and `p1/boot0.sha256` (raw 32 bytes). `pf_emmc_need_release` also requires `boot0.sha256`.
- `tools/emmc-arming-status.sh` unpacks a built `uInitrd` and runs the real helpers with `env -i`, a busybox-applet `PATH`, and `ROOT` unset. It does not copy tree files into a fake root.
- `tests/check_image_arming.sh` is in `make test` and in the image-gate mutations (`config not packed`, `python3 reintroduced`).

## Out of scope

Issue #87, sysctl, AppArmor, signing keys, dev console, fuses, vendor firmware bytes, stock init, `mkrd-blind.sh`.
