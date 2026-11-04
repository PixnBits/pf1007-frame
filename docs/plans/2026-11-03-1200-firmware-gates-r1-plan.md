# Firmware mode output dirs and release gates

## Goal
Release trees stay firmware-free. Dev firmware cannot land in, resolve to, or be packaged from `out/image` or `out/image-devconsole`. Every new gate has a mutation a test catches.

## Wrong if
A symlink, `out/./image`, or nested script leaks firmware into a release output. `mk-sd-image.sh` packages `p1/firmware` in release mode. A gate failure leaves `p1/` in place. `PF_FIRMWARE_DIR` from the environment is accepted. fwtool is in the release initramfs. Tests write `out/image-devfw`.

## Decisions
- Canonicalize `ROOT` and `PF_GEN_OUT` (`realpath -m`) before any mode comparison. Normalize `PF_GEN_OUT` to `$ROOT/<rel>`. Refuse when `out/` or any image output dir is a symlink. Each refusal is its own `mutation-anchor` block.
- On gate failure, `gen.sh` and `pack-boot.sh` remove `$OUT/p1` (and `$BIN/p1` only when `BIN` is distinct and its gate failed).
- `mk-sd-image.sh` (outer, before docker) runs the release gates and refuses `p1/firmware` unless the output is a named dev-firmware dir.
- `image_assert_release_manifest` hashes every `file` source in `initramfs/list.txt`. `image_assert_release_uinitrd` unpacks the mkimage+gzip cpio and runs that check.
- `PF_FIRMWARE_DIR` is command-line only (`PF_FIRMWARE_CONFIRM=1`). Dev mode sets `PF_NO_FIRMWARE=1` as a shell variable and does not export it.
- fwtool stays a host/frame binary and is not in `list.txt.in` until issue 63.
- `extract-firmware.sh` refuses overlapping canonical src/out paths. `extract_gsl` creates the output with `O_EXCL|O_NOFOLLOW`.

## Verify
Docker-free: `tests/fw/*.sh`, `tests/check_image_gates.sh`, `tests/check_image_tree.sh`, `tests/check_image_console.sh`, `tools/check_image_gate_mutations.sh`. Host `cc` of `tools/fw/*.c`. No `make image-*`, no docker, no device.
