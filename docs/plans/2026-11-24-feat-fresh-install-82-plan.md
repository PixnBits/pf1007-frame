# Fresh install firmware load (PF #82)

## Goal

A fresh eMMC install with empty `/data` loads touch and Wi-Fi firmware from eMMC `p1/firmware/` after the card is removed. Failure stays on screen as E-32 and does not start the product UI. Success runs first-run Wi-Fi setup because `prefs.txt` is not seeded with `setup_done=1`.

## Wrong if

- Product UI starts with no firmware staged, or after a failed load.
- Empty `/data` skips first-run setup.
- This tree opens a block device, ships vendor firmware bytes, edits stock init, or adds `PF_INSTALLER_TEST=1` or new `_test_` symbols.
- `known-failing.txt` or `visual-diff-allow.txt` grows.
- SD demo images stop seeding `setup_done=1` (`image/mk-sd-image.sh` stays).

## Units

1. `image/initramfs/pf-firmware-load.sh` stages regular files into `/lib/firmware`, loads `silead`, and shows E-32 on a closed failure. It does not load `aic8800`.
2. `image/initramfs/init` runs that helper on `pf_standalone` after `PF_DATA_DISK` and starts `pf-standalone.sh` only when the helper exits 0.
3. `tools/frame/pf-standalone.proposed.sh` stops writing `setup_done=1`.
4. E-32 copy in `screens_copy.c` and the error tables.
5. Host tests for the helper, the init gate, and the prefs seed. Docs: `docs/FRESH-INSTALL.md` plus cross-links.

## Tests

Happy path stages files, keeps `regulatory.db`, unmounts p1, does not call the error UI, and records the touch load. Missing directory, bad hash, missing Wi-Fi file, missing touch blob, and symlinks exit 1 with E-32 and copy nothing (symlink not followed). `pf_boot=mmc2` mounts `mmcblk2p1`. Init code lines show the helper before `pf-standalone.sh`, and that launch is the success branch only.
