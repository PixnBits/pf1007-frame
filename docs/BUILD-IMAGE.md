# Building the PF1007 boot files

A Linux x86_64 host with Docker and about 20 GB of free disk can build the
boot files from a fresh clone. Nothing here is vendor firmware.

```
make image-boot
```

That fetches pinned tarballs, builds the kernel, U-Boot, the FEL stub, busybox,
iw, and wpa_supplicant inside the image from `docker/image.Dockerfile`, and
writes `out/image/p1/`. The compile step is `docker run --rm --network none`.
Only `image/fetch.sh` uses the network. The image tag is the hash of
`docker/image.Dockerfile` and `docker/snapshot.sources`.

`make image-boot PF_DEV_CONSOLE=1` writes that boot partition under
`out/image-devconsole/` instead. The kernel, U-Boot, FEL stub, and userspace
binaries stay in `out/image/`. A dev-console artifact is never written on the
release path.

`make image-sd` writes `out/image/pf1007-sd.img` (a regular file) after
`image-boot`. With `PF_DEV_CONSOLE=1` the card image is
`out/image-devconsole/pf1007-sd.img`. It is not part of `make test`.
The ext filesystems use fixed UUIDs and hash seeds. Staged trees are
`touch -d @$SOURCE_DATE_EPOCH` and `chown 0:0` before `mke2fs -d`, then
debugfs pins inode atime/mtime/ctime. FAT directory timestamps stay zero.
Two clean `image-sd` builds of the same commit must match on the full
`pf1007-sd.img` hash.

`frame`, `frame-dev`, and image packaging embed placeholders from
`assets/screen-photos/` and `assets/standin/`. They do not need `DESIGN_DIR`
or host Pillow. `tools/check_placeholders.sh` is optional and compares those
JPEGs to a DESIGN_DIR regen when that directory exists.

## Flags

| Name | Meaning |
|---|---|
| `PF_NO_FIRMWARE` | Must be `1` when set. Unset means `1`. Release builds contain no vendor firmware. |
| `PF_DEV_CONSOLE` | Pass `1` on the make command line to add the USB serial root shell, plus `/usr/bin/pf-hw-test`. `list.txt.in` does not name that tool. That build is not for release and writes `out/image-devconsole/`. Unset or `0` leaves the shell and the tool out and writes `out/image/`. An environment setting of `1` is refused. |
| `PF_SILEAD` | `m` (default) or `y`. `m` packs `silead.ko` for first-boot load. |
| `PF_EMMC_TARGET` | `install` (default) or `none`. Written to BUILDINFO. The installer refuses any other value before sourcing a target. `wipe` is still refused there (E-04). `install` writes a regular file only when the test gate allows it. The eMMC block device is written only when armed (`docs/EMMC-ARMING.md`). The record and the boot0 pin match, so arming is true. A production user-area write still requires the runtime SD-boot proof. A marker file is not that proof. The installer boot still loads the read-only DTB. The kernel can open the main user area for the rest of that boot only through the one-way release in that document. |
| `PF_EMMC_BOOT0` | `uboot` (default) or `skip`. Written to BUILDINFO. `uboot` is the one-shot U-Boot boot0 step. `skip` writes nothing and is for development and tests. There is no `linux` value. Linux does not write hardware boot0. |
| `PF_SRC_CACHE` | Download cache. Default `out/src-cache`. |
| `SOURCE_DATE_EPOCH` | Timestamp for the kernel, cpio, and images. Default is the last commit time. `out/.source-date-epoch` records it for compiles that pass `-DPF_SOURCE_DATE_EPOCH` and is rewritten only when the value changes. That file is not copied into `out/frame`, `out/image`, or the initramfs. |
| `PF_FIRMWARE_DIR` | Absolute path of caller-supplied firmware for a developer image. Pass it on the make command line; an environment value is refused. Unset is the release build. Output goes to `out/image-devfw/`, or `out/image-devconsole-devfw/` when `PF_DEV_CONSOLE=1`. Paths are canonicalized and output-dir symlinks are refused. It cannot be combined with `PF_NO_FIRMWARE`. See `docs/FIRMWARE.md`. |

Firmware is installed on the frame by the first-boot installer (issue 63).
A release image does not embed those files. A dev firmware image is not for
publication. `fwtool` is a build and installer tool and is packed in the release initramfs.

`gen.sh` and `pack-boot.sh` remove `p1/` if a firmware gate fails.
`mk-sd-image.sh` runs the release gates and refuses `p1/firmware` before it
calls docker. A symlink at `p1/`, `initramfs/`, `sd-p2/`, or `sd-work/` in
the output directory is refused, and so is a fifo or other non-regular file
under `p1/` or `sd-p2/`. A dev firmware card image is written only as a file
in `out/image-devfw/` or `out/image-devconsole-devfw/`. A path under
`out/image/` or `out/image-devconsole/` is refused.

## What is pinned

`image/sources.lock` lists Linux 6.12.113, U-Boot v2025.10, busybox 1.37.0,
libnl 3.12.0, iw 6.17, wpa_supplicant 2.12, wireless-regdb 2026.09.03, and
e2fsprogs 1.47.0 (debugfs only in the initrd).
U-Boot is the commit-pinned archive on source.denx.de for
`e50b1e8715011def8aff1588081a2649a2c6cd47`, the v2025.10 tag commit.
`image/SIGNATURES.md` records the upstream signature checks. The build does
not run gpg; `image/fetch.sh` checks the sha256 pin.

`regulatory.db` and `regulatory.db.p7s` are copied from the pinned regdb
tarball. They are the upstream signed release files. The kernel loads them as
the regulatory database. They are not vendor Wi-Fi firmware.

The kernel config is `sunxi_defconfig` plus `image/kernel/pf1007.config`.
On this image, `olddefconfig` matched `image/kernel/linux-AM.config` with no
remaining lines. The check still ignores toolchain version and capability
lines (`CONFIG_CC_VERSION_TEXT`, `CONFIG_*_VERSION` other than
`CONFIG_LOCALVERSION`, `CONFIG_CC_HAS_*`, and the other compiler probes), so a
different compiler does not fail the build for those keys alone. `image-kernel`
fails if any other line differs. The shipped `sun6i_mipi_dsi.c` matches Linux 6.12.113, so
that older diff is not applied. The two MMC patches are applied, then
`patches/series`, which includes `pf1007-mmc-rw-release.patch`.
`pf1007-mmc-readonly.patch` is gated on `pf1007,force-ro`. The release
patch can open the main user area for the rest of one installer boot.
The shipping
DTB set includes `sun8i-a33-pf1007-installer-ro.dtb`.
`sun8i-a33-pf1007-emmc.dtb` is staged on `p1` for the eMMC payload.
The SD image is 1121 MiB with FAT16 `PFREPORT` as p4.

`tools/check_repro.sh image` builds `out/image/p1/SHA256SUMS` twice from clean
trees with one `SOURCE_DATE_EPOCH` and one `PF_SRC_CACHE`.

## Wi-Fi modules

`make wifi-modules` builds `aic8800_bsp.ko` and `aic8800_fdrv.ko` against
`out/build/linux` and copies them to `out/image/modules/`. `make image-initramfs`
depends on that target. The compile step is `image_docker` (`docker run --rm
--network none`).

The driver commit is the `third_party/aic8800` submodule. `image/sources.lock`
names it `aic8800-git` (the commit) and `aic8800-tar` (the sha256 of
`git archive --format=tar --prefix=aic8800/` at that commit). `image/fetch.sh`
writes the archive to `$PF_SRC_CACHE/aic8800.tar`. It does not curl those two
lock lines. If that file is already present and matches, or if
`PF_AIC8800_TARBALL` points at a file with the same sha256, fetch does not use
the submodule. The module build never fetches. It extracts only
`src/SDIO/driver_fw/driver/aic8800/{Kconfig,Makefile,aic8800_bsp,aic8800_fdrv}`
into `out/build/aic8800/`, applies `image/patches/aic8800/series` there, and
does not copy firmware out of the submodule. `image-kernel` does not build
in-tree modules, so the module step copies `vmlinux.symvers` to
`Module.symvers` when that file is absent. `CONFIG_MODVERSIONS` is off, and
the copy is the vmlinux export list. GCC keeps the last matching prefix map,
so the module directory, the kernel build tree, and the kernel source are
mapped after `/src`. `__FILE__` strings do not keep the container path or
`out/src`. The firmware gate rejects a path whose text contains `8800` unless
the path ends in `.ko`, and any `firmware/*.bin` path at any depth. When
`pf_mac` is unset and the efuse address is blank, patch `0013` uses a random
locally administered unicast address. Patch `0014` checks tailroom before
each copy into the fixed RX reassembly buffer and drops a fragment that does
not fit. This fixes a reassembly length check found in review. Patch `0015`
gives each reassembly entry one owner, checks an A-MSDU subframe length
before the copy, and uses `GFP_ATOMIC` for allocations taken under the
reassembly lock. This fixes reassembly ownership and A-MSDU bounds found
in review.

`tools/check_repro.sh wifi` fills the shared cache from the tree that has the
submodule, then builds both modules twice from clean copies. Those copies rely
on `aic8800.tar`, not on a submodule git directory.

Incremental builds keep `out/build/linux.built`, `out/build/uboot.built`, and
`out/build/userspace.built`. Each stamp includes the source hash, `IMAGE_TAG`,
`SOURCE_DATE_EPOCH`, the `KBUILD_BUILD_TIMESTAMP` derived from it, and
`PF_BUILD_SHA`. The kernel stamp also includes `PF_SILEAD`. A new commit time
or an overridden epoch rebuilds those three. The kernel stores the timestamp
in its UTS version and pins `KBUILD_BUILD_VERSION` at 1, so a later relink
stays `#1`. U-Boot stores the same instant, and BusyBox stores it in
`AUTOCONF_TIMESTAMP`. The FEL stub embeds no clock and is rebuilt every time.
`image-uboot` writes `out/image/u-boot-sunxi-with-spl.bin` (SD) and
`out/image/u-boot-emmc.bin` (eMMC fragment). The stamp covers both outputs.
Initramfs packing and p1 assembly run on every `make image-boot`; packing
records `PF_NO_FIRMWARE`, `PF_DEV_CONSOLE`, `PF_BUILD_SHA`, and
`SOURCE_DATE_EPOCH` in `pf1007-build`. A dev firmware build records
`PF_NO_FIRMWARE=0` and `PF_FIRMWARE=dev-supplied` there as well.
