# Frame updates

An eMMC frame downloads a signed text manifest and three boot files, keeps them under `/data/update/staged/`, and installs them on a later boot into the inactive slot of the boot partition. The SD card is not an update target. `boot.scr` and U-Boot are not in an update. A recovery card is the way to change those.

The running build is `PF_BUILD_NUM` in `/etc/pf1007-build`. `0` is unnumbered. An unnumbered build never installs an update (`UNNUMBERED`).

## Assets and manifest

The manifest format, the size caps, and the signature are in `docs/SIGNING.md`. Logical names, in order, are `zImage`, `sun8i-a33-pf1007-emmc.dtb`, and `uInitrd`. The signature is checked over the exact manifest bytes, then the text is parsed. Unknown keys, duplicate keys, a bad asset name, or trailing junk are `PARSE`. Decisions use the signed fields and local state only, not the wall clock:

| code | when |
|---|---|
| NOKEY | placeholder public key, or the file is not a usable key |
| NOFILE | key path missing |
| BADSIG | signature does not match the manifest bytes |
| PARSE | manifest shape, size, hash text, or a build of 4294967295 or more |
| BOARD | `board` is not `pf1007` |
| TAG | `tag` is not `v` plus `version` |
| UNNUMBERED | running build is below 1 |
| OLD | `build` is not greater than the running build |
| FLOOR | `build` is not greater than `update.floor` (a floor of 0 is no floor) |
| BAD | `build` equals `bad_build` |
| MINFROM | `min_from` is greater than the running build |

`update.floor` is the highest committed build, at `/data/var/lib/pf1007/update.floor`. `bad_build` is `/data/var/lib/pf1007/bad_build`.

## Hosts

Update fetches use the GET allowlist in `docs/NETWORK.md`: `github.com`, `release-assets.githubusercontent.com`, and `objects.githubusercontent.com`. The repository path is `PixnBits/pf1007-frame`. A redirect to any other host is refused before a connection. Payload reads use the signed size with no slack. The stall limit is 30 seconds and the total limit is 20 minutes.

## Schedule

No network action runs unless update checks are on, the clock is trusted, the link is up, photo sync is idle, and the UI is idle. A "check now" request bypasses only the timer. The first check is 10 minutes plus up to 10 minutes of jitter after the clock becomes trusted, then every 24 hours plus up to 60 minutes. Failures wait 15 minutes, 1 hour, 6 hours, then a day.

Automatic install runs only when a verified bundle is ready, tap-only install is off, the UI is idle, at least 10 minutes have passed since the last touch, and local time is inside a 2 hour window that starts at 02:00 plus 0 to 59 minutes of per-day jitter. A more recent touch offers install and does not start it. Outside that window the UI can offer install. A tap installs when the UI is idle and does not wait for the 10 minutes or the window. The frame has no timezone. The window uses the zone token stored for the UI in `time.txt` (`zone=`), converted with the same rules as the clock screen. A missing or unknown token is UTC. Settings keys are `update_check` (default on) and `update_tap_install` (default off). The settings screens are not in this tree.

Before the three payload files are downloaded, the update directory's filesystem must have room for those bytes plus 8 MiB. Otherwise the fetch stops with `SPACE` and does not download them. The manifest and its signature may already have been read.

## Apply

`/data/update/` is mode 0700, owner `pf1007`. `pf-standalone` creates it when the kernel command line has `pf_slot=`, and clears `tmp/` on that boot. The fetcher writes `tmp/`, then renames a complete set into `staged/` and writes `READY` last. The UI requests install by writing `staged/INSTALL`.

Early in `pf-standalone`, after `/data` is mounted and before Wi-Fi, an eMMC boot with `pf_slot=` and a regular `staged/INSTALL` mounts boot-partition 1 and runs `/usr/sbin/pf1007-apply`. The device is the MMC disk under `1c11000.mmc`, partition 1, mounted `rw,nosuid,nodev,noexec` at `/run/pf-p1`. That directory is created at runtime and is not in the initramfs. The SD card (`1c0f000.mmc`) is never that mount. Apply does not open a block device. It writes only inside `slot-<target>/` and through `fw_setenv`.

Apply steps, each fatal on its own exit code: the request and `READY` exist and fewer than two attempts have been used for this manifest (otherwise staging is dropped); the manifest verifies; `boot_slot` is `a` or `b` and `upgrade_available` is not 1; the active slot still matches its own `SHA256SUMS` and `COMPLETE`; free space covers the new files plus 8 MiB; each file is written as `<name>.new`, fsynced, read back, and renamed; `SHA256SUMS` then `COMPLETE` (the manifest hash) are last; `/data/var/lib/pf1007/pending_build` is written next (the new build number, decimal, temporary file, fsync, rename, directory fsync) before one `fw_setenv -s` writes `boot_slot=<target>`, `bootcount=0`, `upgrade_available=1`. Removing `staged/` does not remove `pending_build`. A successful health commit removes it. A kill after the env write only cleans staging on the next run and leaves `pending_build`.

`apply.attempts` is one line, `<count> <manifest-sha256-hex>`. A count stored for a different manifest counts as 0. An older file that is only a number also counts as 0. The health commit and the rollback path remove the file. That removal refuses a symlinked update directory, then uses `rm -f`, which removes a symlink instead of the file it names.

Root writes into the UI-owned update directory (`apply.result`, `apply.attempts`, and staging cleanup) open the directory with `O_DIRECTORY|O_NOFOLLOW` and create the temporary file with `O_CREAT|O_EXCL|O_NOFOLLOW`. A symlink, or anything that is not a regular file, fails closed and is not followed. `pending_build` and `rollback_notice` are not written in that directory. They live in the root-owned floor directory `/data/var/lib/pf1007` (`root:pf1007`, mode 0750).

The highest build that can be installed is 4294967294. A manifest build of 4294967295 or more is `PARSE`, so the floor can never be pinned at the top of the range.

Exit codes from `pf1007-apply`: 0 ok, 1 usage, 2 not root, 3 verify, 4 environment, 5 active slot damaged, 6 space, 7 I/O, 8 too many attempts, 9 read-back mismatch, 10 busy, 11 killed, 12 no slot. `/data/update/apply.result` stores the code. The production binary takes no `--pubkey`, `--floor`, `--p1`, `--staged`, or `--build` option. Those flags are a usage error. Paths and the running build are the image defaults, and the slot is `pf_slot=` on the command line. Success unmounts `/run/pf-p1` and runs `reboot -f`. Failure unmounts and continues boot. An SD boot has no `pf_slot=` and skips the mount, apply, and the health commit.

## Rollback and the health commit

`image/boot/boot-emmc.cmd` does the counting. It is not the SD `boot.cmd`. While `upgrade_available=1` it does `setexpr bootcount ${bootcount} + 1` and `saveenv`, then if `bootcount` is greater than `bootlimit` (3) it runs `altbootcmd`. That command flips `boot_slot`, sets `upgrade_available=0`, `bootcount=0`, and `rollback=1`, deletes itself, and saves. It is defined in the script and is not left in the saved environment. The fourth boot of a trial is the one that rolls back (counts 1, 2, 3, then rollback). An empty or invalid `boot_slot` becomes `a`. An empty `bootcount` becomes 0. Any `upgrade_available` other than 1 becomes 0, in RAM, without a save.

The script loads `zImage`, `sun8i-a33-pf1007-emmc.dtb`, and `uInitrd` from `/slot-${boot_slot}/` only when `/slot-${boot_slot}/COMPLETE` exists. Otherwise it switches to the other slot in RAM, does not save, and sets `pf_try=fallback`. The command line is the SD standalone line plus `pf_boot=mmc2 pf_slot=<slot> pf_try=<upgrade_available>`, and `pf_rollback=1` when `rollback=1`. `pf_boot=mmc2` is a fixed token. The load itself uses `${devtype} ${devnum}:${distro_bootpart}`.

`tools/frame/pf-update-commit.sh` runs in the background after that mount attempt, on a boot that has `pf_slot=`. It acts when the command line has `pf_try=1` or `pf_rollback=1`. Both paths wait until `/run/pf1007/pf1007-ui.healthy` exists, a `silead_ts` input device exists, `/sys/class/net/wlan0` exists, and `wpa_supplicant` is running. It polls every 2 seconds and gives up after 20 minutes. A give-up writes no floor and no notice. On a trial boot (`pf_try=1` and not `pf_rollback=1`) it then runs `sync` and `reboot -f` only when `fw_printenv` shows `upgrade_available=1` and a canonical `bootcount` below `bootlimit` (3, the same constant as `image/boot/boot-emmc.cmd`). `bootcount` 3 does not reboot, so U-Boot's own counter still reaches `altbootcmd`. If `fw_printenv` fails or the values are not readable, give-up does not reboot. A rollback give-up does not reboot. A healthy boot does not reboot.

A `pf_try=1` commit is one `fw_setenv -s` that sets `upgrade_available=0` and `bootcount=0`. `update.floor` becomes the running `PF_BUILD_NUM` through a temporary file and `rename`. That commit also removes `/data/var/lib/pf1007/pending_build` and `/data/update/apply.attempts`.

A command line with `pf_rollback=1` is the boot after `altbootcmd`, which has `pf_try=0`. The same health wait applies. One `fw_setenv -s` sets `rollback=0`. The script writes `/data/var/lib/pf1007/rollback_notice` and, when `pending_build` in that same directory is a canonical decimal greater than the running build, writes that number to `bad_build`. The running build is never stored as `bad_build`. A missing, empty, non-canonical, or older `pending_build` still writes the notice and leaves `bad_build` alone. This boot leaves `update.floor` unchanged. It removes `pending_build` after the notice is written, and it removes `/data/update/apply.attempts` and a stale `/data/update/rollback_ack`. When both tokens are present, that same single `fw_setenv -s` sets `upgrade_available=0`, `bootcount=0`, and `rollback=0`, and the floor is updated.

The UI cannot delete the floor directory. It acknowledges a notice by writing `/data/update/rollback_ack` with that notice's build number. The notice is pending only while the floor file exists, parses as a canonical build, and differs from the ack. The next root commit or rollback removes the ack when it writes a new notice. The screen copy for that notice is still owned by the screen design.

## Contract with the eMMC U-Boot (#64)

`CONFIG_BOOTCOUNT_LIMIT` stays off. The script counts. Enabling the U-Boot counter as well double-counts and rolls back early.

`fw_printenv` reads `/etc/fw_env.config`. The redundant copies are the eMMC user area, not a hardware partition:

| setting | value |
|---|---|
| `CONFIG_ENV_IS_IN_MMC` | `y` |
| `CONFIG_ENV_REDUNDANT` | `y` |
| `CONFIG_ENV_OFFSET` | `0xF0000` |
| `CONFIG_ENV_OFFSET_REDUND` | `0xF8000` |
| `CONFIG_ENV_SIZE` | `0x8000` |
| `CONFIG_ENV_MMC_EMMC_HW_PARTITION` | unset or 0 (user area) |
| `CONFIG_ENV_MMC_USE_DT` | off, so these offsets are used |

The sunxi default `CONFIG_ENV_SIZE` of `0x10000` must not be left in place. A 64 KiB environment at `0xF0000` overlaps the redundant copy at `0xF8000`. `CONFIG_ENV_MMC_DEVICE_INDEX` has to be the eMMC that Linux calls `mmcblk2`, not the SD card. This tree does not pick that index and does not change the U-Boot defconfig or the U-Boot patches. The SPL size limit stays with #64.

`/usr/sbin/fw_printenv` is built from the pinned U-Boot tree (`image/envtools.sh`, `tools-only_defconfig`, then `envtools` only) as a static ARM ELF. `/usr/sbin/fw_setenv` is a second file with the same bytes. The image has no symlink. The tool selects print or set from `argv[0]`.

No frame test of this environment is meaningful before the eMMC install. The SD-boot U-Boot environment location is unmeasured.

## Failure

| event | result |
|---|---|
| Wi-Fi drop, timeout, 403, 429, 404, or a redirect off the allowlist | nothing staged; the scheduler backs off |
| bad signature, hash, size, board, build, floor, or `min_from` | refuse before a slot write |
| clock untrusted | no update connection |
| `/data` or the boot partition is short of space | preflight error, no slot write |
| power cut during download | `tmp/` is cleared on the next eMMC boot; no `READY` |
| cut during the slot write, before the env flip | the active slot is unchanged; apply retries, then drops staging after two attempts |
| cut after the slot is complete and before the env flip | `pending_build` names the new build; the active slot is unchanged |
| cut during the env write | the redundant environment keeps either the old or the new block |
| trial boots but the UI, touch, or Wi-Fi is not up within 20 minutes | no commit; reboot only while `bootcount` is below 3 and `upgrade_available` is 1, otherwise the fourth boot runs `altbootcmd` |
| both slots have no `COMPLETE` | the script has nowhere to load; the recovery card is the repair |
| a committed build is still wrong | a newer build; the floor blocks going backwards |

## Tests

Host checks, all under `make test`:

- `tests/update/test_boot_emmc.sh` sources `boot-emmc.cmd` under dash and busybox ash. Cases: normal, empty and invalid environment, a missing `COMPLETE` (`pf_try=fallback`, no save), and a pending slot counted 1, 2, 3 then rolled back onto the other slot with `pf_rollback=1`.
- `tools/frame/tests/update-commit/run.sh` covers a non-trial boot, a late healthy file, a missing touch device, `wlan0`, or `wpa_supplicant`, the 20 minute give-up through a test-only tick, one `fw_setenv` on success, removal of `apply.attempts` on commit and on rollback, a trial give-up that reboots only while `bootcount` is below 3, a rolled-back boot (`pf_try=0` `pf_rollback=1`) that writes the notice and `bad_build` from `pending_build` in the floor directory and clears `rollback` in that same call without moving the floor, and a missing or unusable `pending_build` that still writes the notice.
- `tools/check_update_mutations.sh` flips each update anchor and requires the matching suite to fail.
- `tools/frame/tests/update-glue/run.sh` checks that no `pf_slot` does nothing, and that a staged `INSTALL` mounts partition 1 of the identified eMMC, runs apply, unmounts, and reboots only on success.
- `tests/update/test_static_no_blockwrite.sh` rejects `/dev/mmcblk`, `BLKDISCARD`, `BLKZEROOUT`, `ioctl`, and `O_DIRECT` under `src/update` and `tools/update`, and checks `fw_env.config`.
- `tests/update/test_sign_sh.sh` signs with a throwaway key in the test directory and checks `out/bin/pf1007-update-verify`. It also refuses build 4294967295, signs an encrypted throwaway key, and deletes a signature whose self-check fails.
- `tests/update/test_apply_prod_flags.sh` compiles apply without the host test flag and rejects `--pubkey`, `--floor`, `--p1`, `--staged`, and `--build`.
- Manifest, fetch, scheduler, and apply checks from the earlier implementation runs stay in `make test`.

`image/boot/boot.cmd` is the SD script and is not replaced by the eMMC script. The eMMC script source is `/usr/share/pfboot/boot-emmc.cmd` in the initramfs. `image/pack-boot.sh` also compiles it to `out/image/boot-emmc.scr`. That file is not copied onto the SD boot partition.

## What remains

The eMMC install and its U-Boot configuration are #64, including the environment values in the table above and `CONFIG_BOOTCOUNT_LIMIT` left off. A frame test of a real trial boot waits until that install exists. Settings screens are the designer's. The release process is still a person running `tools/release/sign.sh` with a key that is not in this tree, then publishing the manifest, the signature, and the three assets. CI does not sign.

## Supersedes #59 Phase 4: 64 MiB p1, api.github.com, signed FIT

No document under `docs/` described that older plan. This design is the one that replaces it: the boot partition slots are the 256 MiB layout, downloads are GitHub release files rather than `api.github.com`, and the signed object is the text manifest in `docs/SIGNING.md`. A signed FIT image and `fit_check_sign` are not part of this path.
