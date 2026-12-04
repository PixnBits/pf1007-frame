# Kernel one-way user-area release

Date: 2026-12-02. Installer boot only. No device access in this change.

## Decision

The installer DTB keeps `pf1007,force-ro` on mmc2. The kernel may open the main user area for the rest of that boot after a root `CAP_SYS_ADMIN` store of `release` on the main-area attribute. The flag is an in-memory atomic on that card's main `mmc_blk_data`, not a module-global flag. It is not stored. Nothing stores 0 after allocation. A new probe starts closed, and the next boot starts closed. Boot0, boot1, RPMB, `MMC_IOC_CMD`, `MMC_IOC_MULTI_CMD`, and `power_ro_lock` stay blocked on a force-ro host.

## Allow rule

All of these, or the store fails and changes nothing:

- The host DT node has `pf1007,force-ro`.
- The block device is the main user area.
- The caller is capable `CAP_SYS_ADMIN`.
- This card has not already released (`-EALREADY` otherwise). Other cards keep their own flag.
- The buffer is `release` or `release` plus one newline (`-EINVAL` otherwise).
- The cmdline has exactly one `pf_firstboot=auto`, one `pf_uboot_bootdev=0`, and one `pf_uboot_script=mmc:0` (`-EPERM` otherwise). Tokens are whole words separated by space, tab, or newline. A standalone `--` ends the scan.

The installer calls this once on the production write path, after `pf_emmc_user_path` (record, pin, runtime proof, node identity) and before the first user-area write. If the knob already reads `rw`, it does not write again.

## Out of scope

No change to the boot script, the arming pin, the env record, init, or hardware boot0. No signing of the cmdline. Standalone, eMMC, and FEL boots lack the tokens, so the kernel refuses. A dev-console build can reach the knob from a root shell. Anyone who can edit the SD card can forge the tokens and the installer.

## Tests

Host harness for the pure gate, static checks for the patch and the build stamp, installer fixtures for each closed path and for one successful write, and one mutant per gate anchor with zero survivors.
