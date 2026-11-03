# AIC8800 modules (issue 62)

## Goal
`aic8800_bsp.ko` and `aic8800_fdrv.ko` build from a pinned submodule plus an in-tree patch series, inside the image container with `--network none`, and land in the initramfs. No vendor firmware is added.

## Wrong if
A firmware blob, a MAC literal, or a host path is committed. The submodule checkout is patched in place. The cpio list points at `third_party/aic8800` or a firmware file. `make frame` / `make frame-dev` outputs change. Init or `tools/frame` changes.

## Decisions
- Pin `third_party/aic8800` to PixnBits/aic8800 commit `55d82dd8c78861cf034a22cc29ebdd21d93b7349` (radxa SDK V3.0 2024_0327). That tree matches the shipped driver base and the stock firmware revision. The fork hardening branch targets a different tree and is not applied.
- Patches stay in `image/patches/aic8800/series`. They are the local commits from `db0cfa0` through `35b3661`, excluding the temporary debug commit and its revert. The `pf_mac` patch does not carry a fallback address: empty or invalid uses the efuse address when non-zero, otherwise the upstream default.
- `image/fetch.sh` records an uncompressed `git archive` in the source cache. `PF_AIC8800_TARBALL` or a matching cache file skips the submodule. The build extracts only the SDIO driver directory.
- `make wifi-modules` depends on `image-kernel` and uses the same docker, stamp, and no-fuzz patch helper as the kernel. `make image-initramfs` depends on `wifi-modules`. The kernel step leaves `vmlinux.symvers`; the module step copies it to `Module.symvers` when that file is absent (`CONFIG_MODVERSIONS` is off).
- `PF_NO_FIRMWARE=1` stays the only mode. The two module files are the only `*8800*` names `image_assert_no_firmware` allows, and only at `out/image/modules/`.

## Verify
`make wifi-modules`, `bash tests/check_wifi_modules.sh`, `make image-boot PF_NO_FIRMWARE=1`, `make test`, and `make frame-hook-check`. `tools/check_repro.sh wifi` is implemented and not run here. No hardware, no push.
