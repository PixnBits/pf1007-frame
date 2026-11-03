# Image build inputs (issue 60)

## Goal
A fresh clone builds zImage, the blindAM and emmcE DTBs, U-Boot SPL, the FEL stub, and `out/image/p1/` from pinned sources. `PF_NO_FIRMWARE=1` is the only mode. The USB root console exists only when `PF_DEV_CONSOLE=1`.

## Wrong if
Vendor firmware, prebuilt binaries, MAC/IP literals, or host paths are committed. `make frame` / `make frame-dev` outputs change. A test opens a block device. The default init or cpio list contains `ttyGS0` or `getty`.

## Decisions
- Toolchain image is `debian:bookworm` at the same digest as `docker/frame.Dockerfile`, apt from `docker/snapshot.sources`, exact versions.
- Fetch is `image/fetch.sh` into `PF_SRC_CACHE` (default `out/src-cache`). Compile is `docker run --rm --network none`.
- U-Boot source is the GitHub `v2025.10` tag archive. The tag peels to `e50b1e8715011def8aff1588081a2649a2c6cd47`. The denx FTP host did not answer from this network.
- Kernel config is `sunxi_defconfig` + `image/kernel/pf1007.config` + `olddefconfig`. It must match the shipped reference except toolchain lines. `PF_SILEAD=m` selects the module; default is `y`.
- Jadard panel patch is regenerated against 6.12.113. The supplied sun6i file matches vanilla 6.12.113, so no sun6i patch is applied. MMC patches are dry-run only.
- Init keeps the `pf_standalone` path. Lab diag blocks that call unshipped tools, and the lab Wi-Fi stages, are removed and listed in `image/initramfs/README.md`.
- busybox, libnl, iw, wpa_supplicant, and wireless-regdb are built or taken from the pinned tarballs. regulatory.db is the signed file inside the regdb tarball.
- `make test` gains the docker-free image checks. `tools/check_repro.sh image` is implemented and not run here.

## Verify
`make test`, `make frame-hook-check`, `bash tests/check_image_console.sh`, `make image-boot PF_NO_FIRMWARE=1`, and the `PF_DEV_CONSOLE=1` grep. No hardware, no loop devices, no push.
