# Output-tree links and direct gate tests

## Goal
A symlink or other non-regular entry inside an image output tree cannot hide firmware from the release gates or be packaged. A dev firmware SD image cannot land in a release output directory. Every gate a test names is executed against a bad input. Wifi extraction does not write through a symlink.

## Wrong if
A linked `p1/`, `initramfs/`, `sd-p2/`, or `sd-work/` is packaged or scanned as if it were a real directory. A fifo or symlink under `p1/` or `sd-p2/` is packaged. A dev firmware card image is created under `out/image/` or `out/image-devconsole/`, including another filename or a subdirectory. A gate is treated as present because its source text matches, without running it. `extract-firmware.sh` follows a symlink at the output directory, at `silead/`, or at a wifi destination name. A symlink test runs only after `realpath`.

## Decisions
- `pf_assert_tree_no_links` checks the raw path. It refuses a symlink at `p1`, `initramfs`, `sd-p2`, and `sd-work`. It refuses anything under `p1` and `sd-p2` that is not a regular file or a directory (`find -P`, no follow). Missing entries are allowed.
- Release and dev mode call it from `gen.sh` (before creating directories), `pack-boot.sh` (before replacing `p1` and after assembling it), `mk-sd-image.sh` outer (before gates and docker) and inner (before reading `p1`), and from `image_assert_no_firmware` and `image_assert_release_manifest`.
- In dev firmware mode the SD target's canonical parent must be the canonical dev output directory, and the canonical target must not be `out/image`, `out/image-devconsole`, or anything under them.
- Checks that an earlier refusal hides are functions or a check-only hook that runs that check and does not write: `PF_PACK_CHECK_ONLY`, `PF_RESOLVE_CHECK_ONLY`, `mk-sd-image.sh --check-rel-gen`, `mk-sd-image.sh --check-tree-links`, and `pack-boot.sh --check-links`. Tests invoke them with a bad input and require a non-zero status and the refusal text. The two `uInitrd` calls each see a bad archive at the path that call reads.
- Wifi bytes are copied to a temporary name in the output directory and renamed into place. A symlinked output directory or a symlinked `silead/` is refused.
- Symlink tests use the path before canonicalization. A symlink test that cannot fire on a canonical path is removed.
- Each new check has a mutation anchor. Disabling it, including in place while leaving the message text, is caught by a test that runs the check. Existing mutations stay.

## Verify
Docker-free: `tests/fw/*.sh`, `tests/check_image_gates.sh`, `tests/check_image_tree.sh`, `tools/check_image_gate_mutations.sh`, and the same mutation run with `anchor_has` forced to succeed. Host `cc` of `tools/fw/*.c`. No image build, no docker, no device.
