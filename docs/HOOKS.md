# Hooks

Frame-side setup for the binaries this tree builds. Nothing here opens a device.

The clock policy, the CA check, the fetcher, and the install modes below are what this tree builds. Persistent storage is the SD card's ext4 `/data` (Frame, 2026-10-19). The earlier sentence that `/var/lib/pf1007` lives on eMMC is withdrawn. The helper still uses the path `/var/lib/pf1007`; Frame bind-mounts that directory onto `/data`. The helper does not follow a symlink on that path.

## Clock

`pf1007-timeset` is the only program that calls `clock_settime`. The UI, the photo fetcher, and the clock runner do not. Two verbs:

- A step is one decimal unix time. The helper checks the saved floor, the 300-second backward slack (`PF_TIME_SLACK`), and the upper bound (build instant plus 20 years, `PF_TIME_HORIZON`) before it changes the clock. A step does not write the floor file. An NTP result is only a pending time in the clock runner (`pf_time_pending_store`). Nothing is written for it. Pending state is process memory only, and a restart drops it (`pf_time_restart`).
- `floor <unix time>` raises `/var/lib/pf1007/clock.floor` (`PF_TIME_FLOOR_PATH`) and does not call `clock_settime`. The value is a certificate notBefore. The helper never lowers the file. A value below the stored floor leaves the file unchanged and returns 6. The helper refuses a value above the current clock and a value outside the build instant and the upper bound (those return 1). A value equal to the stored floor is rewritten and returns 5.

A step is confirmed only by a verified handshake (certificate verify flags are 0) whose latest notBefore, across the leaf and the intermediates in the verified chain, is at or before the current clock and inside the build instant and the build instant plus 20 years. That notBefore is taken from the chain the verify callback walked (`pf_time_on_tls`). A certificate the server sent that is not in that chain does not move the floor. That handshake clears the pending step and then passes that notBefore to `floor`. The floor file is not written while the step is still pending. The clock and the NTP sample are not the floor value. A notBefore after the current clock, or outside those bounds, is not used: the pending step stays, and the floor file is not written. A failed verify does not clear the pending step and does not write the floor. The trust anchor is not part of that notBefore. The floor only rises: the helper keeps the later of the stored floor and the notBefore.

Agreement for a step that comes from SNTP is 2 of 3 samples within `PF_TIME_AGREE_SEC` (2 seconds), median of that cluster (`pf_time_cluster`). A Frame-side root SNTP helper that replaces `pf1007-timeset` must keep the same policy: nothing persisted until a verified TLS exchange, 2 of 3 agreement, the bounds above, and the backward slack.

The frame helper reads only `/var/lib/pf1007/clock.floor`. Its arguments are a step `<unix time>`, `floor <unix time>`, or `--selftest`. An extra argument, including a path on a step or a floor, returns 2. `--selftest` takes no other argument. It prints the capability state and exits 0. It does not call `clock_settime` and does not write the floor. A test build defines `PF_TIMESET_TEST` and may pass the floor-file path. `make frame` does not define that. `--selftest` is on the frame helper.

The fetcher asks for that update only after a TLS handshake to `global.quickconnect.to` or the relay returns with verify flags clear (`pf_tls_handshake`). The helper cannot see the certificate check. Any process in group `pf1007` that can execute the helper can request a raise. That group is the trust boundary: it should contain only the uid that runs `pf1007-ui` (the fetcher thread and the clock runner today; Follow-up 6 is a later process split).

Exit codes (`src/net/timepol.h`):

| code | meaning |
|---:|---|
| 0 | clock stepped (`PF_TIMESET_STEPPED`) |
| 1 | refused by policy (`PF_TIMESET_REFUSED`) |
| 2 | usage, or startup hardening failed (`PF_TIMESET_USAGE`) |
| 3 | `clock_settime` denied (`PF_TIMESET_CLOCK_DENIED`) |
| 4 | floor write failed (`PF_TIMESET_FLOOR_FAILED`) |
| 5 | floor written (`PF_TIMESET_FLOOR_WRITTEN`) |
| 6 | floor unchanged (`PF_TIMESET_FLOOR_UNCHANGED`): the value was below the stored floor; the file was not written |

A step reports 0, 1, 2, or 3. It does not report a floor result, and a failed floor file is not how a step fails. The floor verb reports 1, 2, 4, 5, or 6. Startup hardening failure is 2, before either verb. Exit 5 is a written floor, so it is not a startup-failure status.

`pf1007-ui` is required to run as a non-root uid in group `pf1007`. On the frame build, uid 0 logs `pf1007: ui is uid 0; fetcher not started` and does not start the fetcher (`pf_synology_fetcher_allowed` in `src/sources/synology.c`, called from `platform/fbdev_main.c`). The same uid logs `pf1007: ui is uid 0; clock sync not started` and does not start the clock runner (`pf_timesync_allowed` in `src/net/timesync.c`). `CAP_SYS_TIME` stays on the helper. The rest of the UI still runs.

Install the helper setuid-root: mode 4750, owner root, group pf1007. `make frame` writes `out/frame/lib/pf1007/pf1007-timeset` mode 0750 and does not set the setuid bit. It does not create group `pf1007` and it does not change the helper's group. File capabilities are not the install.

At startup, before it reads arguments, the helper keeps only `CAP_SYS_TIME`. It clears the ambient set with `prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0)`. It drops every other capability from the bounding set with `PR_CAPBSET_DROP`, from cap 0 through `/proc/sys/kernel/cap_last_cap`, or until that prctl returns `EINVAL` when the file cannot be read. It then calls `capset` with a version-3 header so the permitted and effective sets are only bit 25 (`0x0000000002000000`) and the inheritable set is empty. Bounding-set drops run before `capset`, while `CAP_SETPCAP` is still effective. It then calls `prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)` and closes every inherited fd above 2 (`close_range(3, ~0U, 0)`, otherwise a scan of `/proc/self/fd`, otherwise `sysconf(_SC_OPEN_MAX)`). A closed fd 0, 1, or 2 is reopened on `/dev/null`.

A host run that is not root ignores a drop that fails because the capability is already absent. The same `capset` or bounding-set `prctl` failure while the effective uid is 0 is fatal. `no_new_privs` failure is fatal for every uid. Failure to reopen fd 0, 1, or 2 is fatal for every uid. Those exits are 2 (`PF_TIMESET_USAGE`), the status the helper already returns when it cannot start a request (`clock_gettime` failure uses it too).

The helper does not drop to the real uid. `clock.floor` is created owned by root when the helper is setuid root, so the floor verb cannot run as the caller. `clock_settime` needs `CAP_SYS_TIME` in the effective set. Switching the effective uid only around that call would leave the floor path as root and would not be a smaller rule. The process does one verb and exits. `no_new_privs` and a permitted set of only `CAP_SYS_TIME` are the bound. The caller must not already have `no_new_privs` set, or the kernel ignores the setuid bit and a step fails with 3.

`--selftest` prints `CapInh`, `CapPrm`, `CapEff`, `CapBnd`, `CapAmb`, `NoNewPrivs`, and `ExtraFds`, then exits 0. It does not change the clock. On the device, run `/usr/lib/pf1007/pf1007-timeset --selftest` and expect `CapEff: 0000000002000000`, `CapBnd: 0000000002000000`, and `NoNewPrivs: 1`. The same fields are in `/proc/<pid>/status` (`grep Cap /proc/<pid>/status`) if the process is caught another way. A host test runs the helper under `unshare -r`. In that user namespace the capability sets start full, and `--selftest` drops to `CAP_SYS_TIME` only. The test requires `CapEff`, `CapPrm`, and `CapBnd` to be `0000000002000000`, `CapInh` and `CapAmb` to be 0, `NoNewPrivs` to be 1, and `ExtraFds` to be 0. A skip is a failure. It also checks the mask passed to `capset`, the bounding-set drop list, and the `no_new_privs` and close calls through a test seam.

Installing the helper is Frame-side. F1 is `tools/frame/install-timeset.sh`. The script exits 1 when group pf1007 is missing and prints `group pf1007 is missing`. It does not create the group, and it does not continue after that failure. `--check` exits 0 only when the group exists, and exits 1 with the same message when it does not. The script creates `/var/lib/pf1007` mode 0750, owner root, group pf1007, and installs the helper mode 4750, owner root, group pf1007. `make frame` still writes the build-tree helper mode 0750 and does not set the setuid bit. The manifest lists the installed mode for the helper, 4750 root pf1007, not the build-tree mode, and lists `/var/lib/pf1007` as 0750 root pf1007. After the install line the script runs `chown root:pf1007` and `chmod 4750` on the helper and exits 1 if the setuid bit is not set.

```sh
tools/frame/install-timeset.sh out/frame/lib/pf1007/pf1007-timeset
```

`make frame` copies `tools/frame/install.manifest` to `out/frame/share/pf1007/install.manifest`:

```
/usr/lib/pf1007 0755 root root
/usr/lib/pf1007/pf1007-timeset 4750 root pf1007
/var/lib/pf1007 0750 root pf1007
```

The helper is not linked into `pf1007-ui`. The sha256 of the current pf1007-ui and pf1007-timeset binaries is not published. The sha256 of the current pf1007-prescale binary is not published either. Sizes are in `docs/NETWORK.md`. The security follow-up at b4cba3d had a helper of 466620 bytes, sha256 `9a2f6eed7b953aba6bcb9e06a6771d413bc3d2ccca2e3be7ef444ed7cbaf0d89`, and `pf1007-ui` of 7156780 bytes, sha256 `433efb7264683b7f2b9f46b428a23c2500026a7cdf0ff51fd4adcc7b5238f392`.

`/var/lib/pf1007` must persist across reboot. Frame places it on `/data` with a bind mount. The helper does not follow a symlink at any component of that path. It opens the directory with an openat walk, `O_NOFOLLOW|O_DIRECTORY` on each component, and checks that each directory is owned by uid 0 and is not writable by group or other. A test build also accepts a directory owned by the expected uid. The floor file is created mode 0644, owned by the effective uid, so a setuid-root run owns it as root. `open` uses mode 0644 and `fchmod` pins 0644 against the caller's umask. The temp name is `clock.floor.tmp` in that directory. The helper removes a stale temp with `unlinkat`, which does not follow a symlink, then creates the file with `O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC`, writes, `fsync`s, and `rename`s over `clock.floor`. A symlink at `clock.floor` is refused and is not followed. A directory `fsync` failure returns an error (the floor verb exits 4) and leaves the renamed file in place. The directory must already exist. The helper does not create it. A stored floor that is not a strict decimal integer, or that is later than the build instant plus 20 years, is not accepted. The floor then stays the build instant.

Every directory in the walk must pass that owner and mode check. Mode `0770` and mode `01770` are refused: the sticky bit does not allow group or other write. Mode `0750` root:pf1007 is the install. The floor file is mode 0644, so group `pf1007` can read it when the directory is searchable by that group. `/run` is RAM and is not used for the floor or for a pending time. If `/var/lib/pf1007` does not survive a reboot, `clock.floor` is missing and the floor falls back to the build instant (`PF_SOURCE_DATE_EPOCH`). That fallback is safe: it does not keep a future time. It is weaker, because the floor starts over every boot.

## CA bundle

The fetcher reads `/usr/share/pf1007/pf1007-ca.pem` (`PF_CA_PATH`) and no other path. The sha256 from `third_party/LOCK` is compiled into `k_ca_sha` and checked before the file is parsed (`pf_ca_read`). Hex `80eedd808e4cbd6fd42e125da2ea225fd1365d8e29edef8bcc45ff8bc7044ce2`. The bundle is 121 certificates, ca-certificates 20260601. A hash mismatch, a short read, or a certificate count other than 121 is a hard error and does not fetch. `make frame` installs that one copy under `out/frame/share/pf1007/`. It does not install an `/etc` copy, and the config file has no `ca_path` key.

## Storage

A new download needs 8 MiB free (`PF_STORAGE_ITEM_BUDGET`) under both a 200 MiB reserve (`PF_STORAGE_RESERVE_BYTES`, `statvfs` available bytes) and a 1 GiB photo-store quota (`PF_STORAGE_QUOTA_BYTES`, regular files in the photo directory, one directory deep). The status string is `storage_full` (SPEC 07z). Already stored renditions are left in place. The source UI reads that state and shows 07z. Screenshots stay on the pinned layout. `storage_full` does not raise the 20s chip.

## Early-build pieces

- `/usr/lib/pf1007`, mode 0755, owner root, group root.
- `/usr/lib/pf1007/pf1007-timeset`, mode 4750, owner root, group `pf1007`. The helper keeps only `CAP_SYS_TIME`, sets `no_new_privs`, and closes inherited fds at startup. `make frame` writes mode 0750. Frame's install sets 4750.
- `/var/lib/pf1007` on `/data` (bind mount). Holds `clock.floor`. Root-owned `0750`, group `pf1007`. The helper refuses group or other write, including mode `01770`. The manifest lists `0750`.
- `/usr/share/pf1007/pf1007-ca.pem`, the pinned bundle. No `/etc` copy.
- `pf1007-ui` started as a non-root uid in group `pf1007`.

The full image list is Early device build below.

## Follow-up 6 — separate fetcher process

`platform/fbdev_main.c` starts the fetcher as one thread inside `pf1007-ui` (`pf_synology_service_start`) and the clock runner as a second thread (`pf_timesync_service_start`). It joins both on `SIGTERM` or `SIGINT` (`pf_synology_service_stop`, `pf_timesync_service_stop`). Screenshots and the simulator link `backend/backend_fake.c` and do not start either thread (`Makefile` `SCREEN_SRCS`, `SIM_SRCS`). The clock runner does not need a Synology config.

Splitting it is a later change, not this round. `pf1007-fetch` would be its own uid, with no `CAP_SYS_TIME`. `pf1007-timeset` stays a third binary and is the only `clock_settime` caller. The fetcher would read the mode-0600 secrets file (the owner must be that uid) and write only `synology.state` and the photo directory. The UI would only read the status file and the photo directory. There is no other IPC in that design.

The state file is `<config>/synology.state`, written by `write_state` → `pf_config_write` after `pf_config_set_dir`. It is not in the photo directory. `synology.index` is in the photo directory (`openat` on the photo fd).

## DHCP hook

`tools/frame/udhcpc.script` is installed by `make frame` to `out/frame/share/pf1007/udhcpc.script`, mode 0755. Image path `/usr/share/pf1007/udhcpc.script`.

Frame runs it from a root `wpa_cli -a` action script. The UI has no privileged request for DHCP.

On `CTRL-EVENT-CONNECTED`, the device action script still runs the one-shot client until PF1007 Frame applies `tools/frame/wpa-action.proposed.sh`:

```sh
udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -q -n -t 5
```

`-q` exits after one lease and `-n` exits when none arrives, so the address is kept past the lease. The proposed client stays up and renews:

```sh
udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -p /run/pf1007-udhcpc.wlan0.pid -t 5 -b
```

On `CTRL-EVENT-DISCONNECTED`, the action script releases the lease. The script handles `deconfig`, `bound`, `renew`, and `leasefail`. It sets the address and prefix, the default route via the first router only, and `nameserver` lines. It replaces the resolv file atomically. The script has no environment test hooks. The host test runs a substituted copy. On `renew`, the flush and the add are skipped only when that address is the only IPv4 address. `bound` always flushes and adds. It does not set a host name, start time sync, or add any other route (`docs/NETWORK.md`). `/etc` is RAM. The script is the only writer of `/etc/resolv.conf` shipped here. busybox 1.35 has `udhcpc` and does not have `ntpd`.

The proposal logs to `/run/pf1007-wpa-action.log` (created 0600, root-owned). A symlink, any other non-regular file, or a different owner is refused, and logging goes to `/dev/null`. A regular root-owned log larger than 64 KB is truncated in place. udhcpc and deconfig run with a clean environment (`env -i`, the fixed `PATH`, and `LC_ALL=C`). Their output goes to that log. `PATH` is `/sbin:/usr/sbin:/bin:/usr/bin`. Owner checks use `stat`. A stop requires comm `udhcpc`, the pidfile path on the command line, all four `Uid:` fields root, `/proc/<pid>/exe` equal to `/bin/busybox` or that path with ` (deleted)` (logged once), and a root-owned pidfile. There is no environment test mode. The host test runs a substituted copy. The device script still logs to `/tmp/wpa-action.log` until PF1007 Frame applies the proposal.

## Binaries and install paths

`make frame` links `out/frame/pf1007-ui` statically from `FRAME_SRCS`, links `out/frame/pf1007-prescale` (mode 0755) and `out/frame/lib/pf1007/pf1007-timeset` (mode 0750), and copies the trees below. It does not chmod `pf1007-ui`. The previous build of that path was mode 0755. It prints the sha256 of `pf1007-ui` and `pf1007-prescale`, and the prescaler's size. The prescaler link does not embed `PF_BUILD_SHA` or `SOURCE_DATE_EPOCH`.

| out path | image path | mode | what |
|---|---|---|---|
| `out/frame/pf1007-ui` | `/usr/bin/pf1007-ui` | 0755 (link default; `make frame` does not chmod) | UI. `platform/fbdev_main.c` `main`. Includes `platform/ready.c`, `platform/supervise.c`, `platform/priv.c`, `platform/reset.c`, and the fetcher thread. |
| `out/frame/pf1007-prescale` | `/usr/bin/pf1007-prescale` | 0755 | Static armhf prescaler. The fetcher runs it for `<stem>.land.jpg`, `<stem>.port.jpg`, and `<stem>.json`. |
| `out/frame/lib/pf1007/pf1007-timeset` | `/usr/lib/pf1007/pf1007-timeset` | `make frame` writes 0750. Device install 4750 root:pf1007. Directory `/usr/lib/pf1007` is 0755 root:root | Only `clock_settime` caller. See Clock. |
| `out/frame/share/pf1007/defaults/` | `/usr/share/pf1007/defaults/` | 0664 (source mode, `cp -f`) | `assets/defaults/*.{land.jpg,port.jpg,json}`. `pf_defaults_dir` in `photo/show.c`. |
| `out/frame/share/pf1007/pf1007-ca.pem` | `/usr/share/pf1007/pf1007-ca.pem` | source mode, `cp -f` | Pinned CA bundle. |
| `out/frame/share/pf1007/udhcpc.script` | `/usr/share/pf1007/udhcpc.script` | 0755 | DHCP hook. |
| `out/frame/share/pf1007/install.manifest` | with the share tree | source mode | Modes in Clock. |
| `out/frame/share/doc/pf1007/fonts/OFL-Literata.txt` | `/usr/share/doc/pf1007/fonts/` | 0644 | OFL text. |
| `out/frame/share/doc/pf1007/fonts/OFL-SourceSans3.txt` | `/usr/share/doc/pf1007/fonts/` | 0664 | OFL text. |

Not installed by `make frame`. Host tools only:

| binary | built by | exit |
|---|---|---|
| `out/bin/pf1007-prescale` | `photo/prescale_main.c` | Host tool, not the image binary. 0 when the source dir opens; 1 on usage or if it cannot open; 2 for a HEIC or HEIF `--file`. `nice(19)` is best-effort on the host. `--quality` default 90. `--keep-exif`. `--file <src> <out_dir> <stem> [album]`. |
| `out/bin/pf1007-screens` | `make screenshots` | 0 or 1. Not a device program. |
| `out/bin/pf1007-sim` | `make sim-build` | see Exit codes. |
| `out/bin/pf1007-test`, `out/bin/pf1007-asan`, `out/bin/pf1007-timeset`, `out/bin/pf1007-timeset-prod` | `make test` | host only. The prod helper is built without `PF_TIMESET_TEST`. |

JPEG decode runs in the UI process (`photo/decoder_jpeg.c`, worker thread nice 10 in `photo/worker.c` `setpriority`). `max_memory_to_use` is 64 MiB. On the frame the fetcher runs `/usr/bin/pf1007-prescale` in a child: `RLIMIT_AS` 128 MiB, nice 10, affinity off the UI CPU (the same CPU the decode thread records), 60 s timeout, then `SIGKILL`. Each rendition is written to a temp file and renamed. The JSON is renamed last. A failure writes an error JSON the same way, marks the photo failed, and counts toward 20s. HEIC and HEIF are skipped and counted as unsupported. They are not a failed photo and they do not get an error JSON. An unprivileged HEIC sandbox is not implemented. NOT YET (ROADMAP 5.2 / SPEC §15.1).

## Command-line flags

`pf_cli_parse` in `ui/screen_names.c` is the parser for `platform/fbdev_main.c` and `platform/sim_sdl.c`. Unknown arguments return 1. No other flags.

| flag | default | who |
|---|---|---|
| `--list-screens` | off | Prints 64 names (`pf_screen_list_print`) and returns 0. No framebuffer, no ready file. |
| `--screen <name>` | off | Dev pin. `pf_app_jump`. Sets `pf_ready_set_dev_only(1)` in `platform/fbdev_main.c` before `lv_init`, so no ready file is written. Aliases `03-wifi-password-upper` and `03-wifi-password-caps`. Unknown name returns 1. Compiled into `pf1007-ui`. The shipped unit must not pass it. |
| `--config-dir <dir>` | see below | `pf_app_init` → `be_init` → `pf_store_init` → `pf_config_set_dir`. |
| `--photo-dir <dir>` | see below | Wins over the `photo_dir` file. `pf_config_resolve_photo_dir` in `config/config.c`. The fetcher is started with that resolved directory. |

| variable | read by | default |
|---|---|---|
| `PF_CONFIG_DIR` | `ensure_dir` in `config/config.c`, only when `--config-dir` was not passed (`pf_config_set_dir` is not called) | `/config` |
| `PF_DEFAULTS_DIR` | `pf_defaults_dir` in `photo/show.c` | `/usr/share/pf1007/defaults` |
| `PF_TRACE` | `pf_trace_init` in `platform/trace.c` | off. On only when the value is exactly `1`. Stderr `pftrace` lines. |
| `PF_RUN_DIR` | `run_dir` in `platform/ready.c` and `platform/priv.c` | `/run/pf1007` |
| `PF_BUILD_SHA` | make, passed into the frame container with `-e` | `git rev-parse HEAD`, or `unknown` |
| `NOTIFY_SOCKET` | not read | sd_notify is not supported. No libsystemd. This process must not write `READY=1` to an inherited socket. |

Photo directory precedence (`pf_config_resolve_photo_dir`): non-empty `--photo-dir`, else the first line of `<config>/photo_dir`, else `/data/photos` (`pf_photo_dir_default`). There is no RAM photo cache directory. Decode buffers are in-process.

The simulator (`platform/sim_sdl.c`) passes `out/sim-config` unless `--config-dir` is set. It has no ready file (`platform/ready.c` is not in `SIM_SRCS`), no heartbeat, and no watchdog (`platform/supervise.c` is not in `SIM_SRCS`). Its poll timeout is capped at 1 s (`pf_poll_bound_ms`). It does not start the fetcher. The screenshot binary (`platform/headless.c`) does not call `pf_cli_parse` and does not link `platform/ready.c` or `platform/supervise.c`.

Host `out/bin/pf1007-prescale` flags are above. The image binary is `out/frame/pf1007-prescale`, installed at `/usr/bin/pf1007-prescale`. The fetcher is the caller (`photo/prescale_run.c`). The host CLI's `nice(19)` is not the frame policy.

## Directories

Frame creates the directories. Frame init creates `/run/pf1007` as uid 1007, gid 1007 (the UI user), mode 0700. The UI does not create `/run/pf1007`, `/var/lib/pf1007`, or `/config`. `pf_config_write` creates missing parents of a file it writes: a parent whose final component is `secrets` is mode 0700, other parents 0755, then umask.

| path | lifetime | mode | writer | contents |
|---|---|---|---|---|
| `/data` | SD ext4, survives reboot | Frame | Frame | Persistent store. |
| `/config` | bind from `/data/config` | owned by the UI uid | UI | Prefs and secrets. |
| `/config/secrets/` | same | 0700 | `mkdir_parents` in `config/config.c` | Secrets only. |
| `/config/prefs.txt` | same | 0644 | `pf_store_prefs_set` | `interval_s`, `shuffle`, `sleep_scheduled`, `sleep_off_min`, `sleep_on_min`, `dark_off`, `brightness`, `theme`, `setup_done`, `captions`. Defaults in `pf_store_prefs_defaults` in `backend/store.c` (interval 60, shuffle 1, sleep 22:00–07:00, dark_off 1, brightness 0, theme 0, captions 1). |
| `/config/sources.txt` | same | 0644 | `save_sources` | One source per line, tab-separated. A missing file is created empty. A file that is only the old `example-nas` seed (host `example-nas.local`, keep 0, generation 0) is cleared on load. Google kinds are dropped on load. |
| `/config/photo_dir` | same | 0644 | the operator, or a later writer | One path. Reset does not remove it. |
| `/config/orientation.txt` | same | 0644 | `write_orient` / `choose_auto` in `ui/app.c`; reset in `platform/reset.c` | `enabled=0` or `1`, and `fixed=R0` or `R90` (the last Landscape or Portrait choice). Automatic writes `enabled=1` and does not change `fixed`. Landscape and Portrait write `enabled=0`. Reset writes `enabled=0` and `fixed=R0`. Not a field of `be_prefs_t`. Read when the splash ends and at test launch. A missing file leaves the panel alone and turns automatic off. |
| `/config/ui/other_slot` | same | 0644 | the image or the update daemon, not the UI | Exact lines `valid=1` and `slot=a` or `slot=b`. Missing, `valid=0`, or any other slot means the other slot is not offered. |
| `/config/ui/reset.pending` | same, unlinked when the erase finishes | 0644 | `platform/reset.c` | `v=1`, `erase_sources=0` or `1`, and `phase=config`, `files`, or `cache`. The next boot resumes the erase. Resume does not itself request a reboot. |
| `/config/wifi.txt` | same | 0644 | `remember_wifi` in `backend/backend_fake.c` | `connected=` and `ssid=`. The fake backend. Not `wifi.conf`. |
| `/config/secrets/wifi-<id>` | same | 0600 | `pf_store_secret_put("wifi", ...)` from the fake `be_wifi_connect` | Fake password file. Sanitized id (`secret_rel`). Not the frame file. |
| `/config/secrets/wifi.conf` | same | 0600, owner UI uid | `store_saved` in `backend/wpa_ctrl.c` via `pf_config_write(..., secret=1)` | `v=1` and `network` blocks. UI cap is 4 KiB. Frame build only. The fake still uses `wifi.txt`. |
| `/config/secrets/synology.conf` | same | 0600, owner UI uid | frame and fake source add, or a hand-placed file | `share_url` and optional `password`. The fetcher reads this file. Add writes it only after the check is ok. A failed certificate check, including a self-signed certificate, does not write it. A group- or other-readable file is refused. |
| `/config/synology.state` | same | 0600 | fetcher `write_state` | Status. Source screens and the 20s chip read it. The UI does not write it. |
| `/config/ui/quick_restarts` | same | 0644 | `write_quick` in `platform/boot.c` | `count=` and `splash_ms=` (`splash_ms` is `CLOCK_REALTIME`). |
| `/config/ui/upgrade_available` | same | 0644 | not written by this tree | Missing reads as 0 (`pf_boot_upgrade_available`). Non-zero does not increment the quick-restart count. |
| `/data/photos` | survives reboot | UI uid | fetcher, and the operator | Renditions. Default photo dir. |
| `/var/lib/pf1007` | must survive reboot, on `/data` | manifest 0750 root:pf1007. The helper refuses group or other write on every directory in the path, including mode `01770`, and requires each directory to be owned by uid 0 | `pf1007-timeset` | `clock.floor`, mode 0644. If this path is RAM, the floor resets to the build instant each boot. |
| `/run/pf1007` | RAM, Frame init creates it | 0700, uid 1007, gid 1007 | UI writes files inside | Ready file, heartbeat, healthy, `priv-request`, `wpa-reapply`, private wpa client dir. The UI does not create this directory. |
| `/run/pf1007/pf1007-ui.ready` | RAM | 0644 before umask | `pf_ready_on_present` | See Ready signal. |
| `/run/pf1007/pf1007-ui.heartbeat` | RAM | 0644 before umask | `pf_supervise_pump` | See Heartbeat. Rewritten about every 5 s. |
| `/run/pf1007/ui.lock` | RAM | 0600 | `pf_single_acquire` in `platform/single.c` | See Single instance. `flock` is the authority. The `pid=` line is diagnostic. The UI does not create `/run/pf1007`. |
| `/run/pf1007/pf1007-ui.healthy` | RAM | 0644 before umask | `pf_supervise_pump` | See Healthy. Written once. Clean exit leaves it. The next UI start removes it. |
| `/run/pf1007/wpa/` | RAM | stage2 0700, then the client fchmods 0750 | stage2 creates it; `ensure_client_dir` in `backend/wpa_ctrl.c` fchmods it | Private directory for the wpa client socket. `tools/frame/pf-standalone.proposed.sh` creates `/run/pf1007` and this directory mode 0700. The client opens an existing directory with `O_DIRECTORY|O_NOFOLLOW` and `fchmod`s 0750. |
| `/etc/resolv.conf` | RAM | script | udhcpc script only | Nameservers. |
| `/run/pf1007/wpa-reapply` | RAM | 0644 | `touch_reapply` in `backend/wpa_ctrl.c`, after the creds rename | Reapply trigger. One `ssid_hex=` line, or empty, from the UI. The watcher accepts that hex only when no byte follows the first newline. Not the passphrase or the PSK. |
| `/run/pf1007/priv-request` | RAM, replaced by the next request | 0644 | `pf_priv_request` in `platform/priv.c` | `id=<unsigned>`, `verb=reboot` or `poweroff` or `rollback`, and `slot=a` or `slot=b` only for rollback. Atomic temp, fsync, rename, fsync of the directory. One request at a time. Stage2 reads the file as the UI user and fails closed. |
| `/run/pf1007/priv-ack` | RAM | 0644 | the Frame root daemon | `id=` of that request and `result=ok`, or `result=` anything else to reject it. The UI polls the file. It does not listen. |
| `/run/wpa_supplicant/wlan0` | RAM | group `pf1007` | wpa_supplicant, Frame | Control socket. The UI connects from `backend/wpa_ctrl.c`. It does not create this socket. |

Atomic write (`pf_config_write`): temp in the same directory, `O_CREAT|O_EXCL|O_WRONLY`, mode 0600 when `secret` is non-zero and 0644 otherwise, fsync the file, `rename`, fsync the directory. No `chmod` after create. A crashed temp name is abandoned and a second name is tried. The ready file uses the same shape in `pf_ready_on_present`. The heartbeat and healthy files use the same shape in `write_atomic` in `platform/supervise.c` (mode 0644, `O_CLOEXEC`). A missing run directory does not create it and does not exit: the in-memory heartbeat stamp still advances.

Umask applies. The shipped unit should use umask 022 so 0644 and 0600 stay as passed. 0600 and 0700 are unchanged by umask 022.

`inotify` on the photo directory (`watch_user_dir` in `ui/app.c`) is `inotify_init1(IN_NONBLOCK|IN_CLOEXEC)` and mask `IN_CLOSE_WRITE|IN_MOVED_TO|IN_CREATE|IN_DELETE|IN_MOVED_FROM`. It is not a listening socket. If it cannot be opened, the directory is scanned on the next natural wake.

## Users and privileges

This tree does not create users or groups. Frame does.

| process | uid | group | capabilities |
|---|---|---|---|
| `pf1007-ui` | non-root | `pf1007` | none. Must not hold `CAP_SYS_TIME`. |
| fetcher thread | same uid as the UI | same | Refuses to start when uid is 0. |
| `pf1007-timeset` | setuid root (euid 0); the real uid is the caller. Also a root SNTP service | file group `pf1007`, mode 4750 | Keeps only `CAP_SYS_TIME` in permitted, effective, and the bounding set. Sets `no_new_privs`. Closes inherited fds. Does not drop to the real uid. |
| `pf1007-fetch` (Follow-up 6) | its own uid | `pf1007`, so it can exec the helper | no `CAP_SYS_TIME`. NOT YET. |
| udhcpc action script | root | | DHCP only. Not the UI. |
| wpa reapply daemon | root | | Watch `/run/pf1007/wpa-reapply` (mtime poll). The UI writes that file. The daemon is Frame's. |

Group `pf1007` members: the UI uid only, today. Follow-up 6 adds the fetch uid. Root does not need to be a member.

Device and sysfs access for that uid:

| node | access |
|---|---|
| `/dev/fb0` | read/write |
| `silead_ts` event node under `/dev/input` | read |
| `axp20x-pek` event node under `/dev/input` | read |
| `/sys/class/backlight/backlight/max_brightness` | read |
| `/sys/class/backlight/backlight/brightness` | write |
| `/sys/class/backlight/backlight/bl_power` | write |
| `sc7a20` `in_accel_x_raw`, `in_accel_y_raw`, `in_accel_z_raw` | read. The device is the `iio:deviceN` whose `name` file is exactly `sc7a20`, not a fixed index. `platform/accel.c`. Not a privileged request. |
| `sc7a20` `sampling_frequency`, `sampling_frequency_available` | read. Write `sampling_frequency` only when the process is allowed to. The choice is the lowest listed rate at or above 20 Hz (the frame list picks 25). A listed current rate that is already at least 20 Hz is left alone. A refused write is not fatal. |
| `/sys/bus/iio/devices/iio:device*/name` | read |
| `/sys/bus/iio/devices/iio:device*/in_voltage0_raw` | read |
| `/run/wpa_supplicant/wlan0` | group `pf1007`. wpa_supplicant creates it. The UI only connects. |
| `/run/pf1007` | uid 1007, gid 1007 (the UI user), mode 0700, created by Frame init |
| `/config`, `/data/photos` | owner UI uid |
| `/var/lib/pf1007` | group `pf1007`, mode 0750, on `/data` |

Backlight is a direct sysfs write by the UI (`pf_backlight_sysfs` in `platform/backlight.c`). It is not a privileged request. Time set is `exec` of `pf1007-timeset`, not a socket. The light sensor is a direct sysfs read by the UI (`pf_light_sysfs` in `platform/light.c`). It is not a privileged request and it never writes sysfs.

## Device nodes

Discovery is by name, except the framebuffer and the backlight, which are fixed paths. A missing power key, backlight, or light sensor logs one line and the UI continues. A missing framebuffer exits 3. A missing touch exits 4. Those lines go to stderr. Nothing is written to `/dev/fb0` as an error.

| device | how | if missing |
|---|---|---|
| `/dev/fb0` | fixed path. `lv_linux_fbdev_set_file` then `map_fb` (`open` `O_RDWR`) in `platform/fbdev_main.c` | `pf1007: /dev/fb0 unavailable`, exit 3. Ready file left as it was. If `set_file` works and `map_fb` fails: `pf1007: framebuffer map failed; stock flush kept`, and the ready file is still written after handoff once the main loop is servicing. |
| touch | `open_touch_fd` in `platform/fbdev_main.c`. Same name scan as `pf_input_scan_dir("/dev/input", "silead_ts", ...)`, then `O_RDONLY\|O_CLOEXEC\|O_NONBLOCK`. The scan itself logs nothing. | `pf1007: touch open failed`, exit 4. One line. The same line and code if a later reopen in the loop fails. |
| power key | `open_named("axp20x-pek")`, same scan. `EV_KEY` / `KEY_POWER`. | `pf1007: input axp20x-pek not found`. |
| backlight | `pf_backlight_sysfs(NULL)` → `/sys/class/backlight/backlight`. Reads `max_brightness`. Writes `brightness` and `bl_power` (blank 4, unblank 0). | `pf1007: backlight unavailable`. |
| light | Frame (`PF_TARGET_FRAME`, including frame-dev) calls `pf_light_sysfs(NULL)`. It scans `/sys/bus/iio/devices/iio:device*/name` for exactly `pf1007-lradc-light` and reads `in_voltage0_raw` with `open`/`read`/`close` (`O_RDONLY`, `O_CLOEXEC`, `O_NOFOLLOW`, `O_NONBLOCK` on the final file). Host, sim, screenshots, and tests call `pf_light_fake`. | One line, `pf1007: light sensor unavailable`, then continue. No reading is 35% at night and 80% by day. |
| accelerometer | `platform/accel.c` reads `name`, the raw axes, and `sampling_frequency` / `sampling_frequency_available`. The frame root is `/sys`. `pf_accel_set_root` is compiled only with `PF_TEST` and is not in the frame binary. `bus/iio/devices/iio:deviceN` is a symlink followed only when `realpath` stays under `<root>/devices/`. `name`, the rate files, and the raw files are `O_NOFOLLOW` and must be regular files. The open directory is cached. A failed raw read may rescan, at most once every 3 s. `pf_accel_present` does not walk sysfs on each call. A reader thread does the blocking reads. | Automatic stays unavailable when no device is present. No extra log line for a missing device. The picture stays at `fixed`. A rate write that fails logs once and the UI keeps running. |
| `/dev/urandom`, `getrandom` | TLS and DNS call `getrandom`. That call must not block (F10). | |
| cpufreq | not written. `docs/LATENCY.md`. | |

Automatic rotation (`ui/app.c`, `platform/accel.c`). About 1000 counts is 1 g. A candidate needs one axis at `|v| >= 600` and at least 200 counts ahead of each other axis. The reader thread samples about once a second when the rate write succeeds (it sleeps about 800 ms between 3-axis reads, and about 1 s while Automatic is off). Two agreeing samples of a new pose must span 1500 ms. The first sample only starts the window. A gap longer than the freshness limit starts it again. That limit is 2000 ms, or 2.5 times the measured 3-axis read when that is longer, and it never exceeds 30 s. A cached sample older than the limit does not rotate. Seeing the same sample again inside the limit does not drop the candidate. A disagreeing pose, a flat or tied or weak sample, a failed read, or a blocked screen drops the candidate. The main loop only copies that cache. `pf_app_next_ms` still wakes every 250 ms while `enabled=1` and the device is present. The reader is not the photo worker. Shutdown joins it.

At 1 Hz each axis blocks about 2 s, so the read is about 6 s and the next sample is about 6.8 s later, after the 800 ms pause. The limit is then 15 s, and the second sample commits. Worst case, the pose settles just after a publish, so the next sample only starts the window and the one after commits: two periods, about 13.6 s. At 25 Hz the read is a fraction of a second, the limit stays 2000 ms, and a 1 s cadence still turns in about 1.5–2 s.

On open, the reader reads `sampling_frequency_available` and `sampling_frequency` from that device directory. A 3-axis one-shot blocks about 6/ODR seconds, so the rate has to be at least 20 Hz for the read to stay under 0.3 s. The write is the lowest listed rate at or above 20 Hz. On the frame list `1 10 25 50 100 200 400 1600` that is 25. A listed current rate that is already at least 20 Hz is left alone. If no listed rate qualifies, the highest listed rate is written and one line says it is too slow. A missing file, a bad list, or a refused write is one stderr line, `pf1007: accel rate ...`, and is not fatal. At the 1 Hz boot rate the UI cannot raise the rate. Automatic still rotates from two samples about 6.8 s apart. Worst case is about 13.6 s. The rate write is what makes the turn take about 2 s.

| gravity | pose | logical | LVGL | present |
|---|---|---|---|---|
| `-X` down | R0 | 1280×800 | `LV_DISPLAY_ROTATION_270` | landscape panel, copied |
| `-Y` down | R90 | 800×1280 | `LV_DISPLAY_ROTATION_0` | portrait panel, copied. Right edge down. |
| `+X` down | R180 | 1280×800 | `LV_DISPLAY_ROTATION_90` | the R0 panel turned 180 |
| `+Y` down | R270 | 800×1280 | `LV_DISPLAY_ROTATION_180` | the R90 panel turned 180. Kickstand portrait. |

`|z|` dominant, a tie, a value under 600, `|v| > 4096`, or a failed read keeps the current orientation and drops a pending candidate. Two or more `sc7a20` entries: the lowest `iio:deviceN` index (`iio:device2` before `iio:device10`). The first time more than one matches, one stderr line is `pf1007: more than one sc7a20`. A device link that resolves outside `<root>/devices/` is skipped. A symlink `name`, rate, or raw file fails that open.

`orientation.txt` stays `enabled=` and `fixed=R0` or `fixed=R90`. `fixed=R90` is the Portrait setting. Its transform is the kickstand portrait, R270, not clockwise R90. Loading that file at boot applies R270. `pf_app_set_portrait(1)` is still clockwise R90 (`LV_DISPLAY_ROTATION_0`) for the logical-portrait tests. Only Automatic reaches R180. Automatic reaches R270 as well, and that is the same transform as fixed Portrait. Switching from fixed Portrait to Automatic while `+Y` is down does not flip. R90 and R270 use portrait layouts. R0 and R180 use landscape layouts. The photo cache stays one landscape buffer and one portrait buffer. The 180 flip is at present time.

The picture does not turn while a finger is down (the pointer, a contact, the two-finger hold, or a button hold), while the panel is blank, during splash, on a pinned screenshot, before setup is done, on a keyboard (`03-wifi-password`, `03n-network-name`, `06k-synology-keyboard`, `06kp-synology-password`, and the symbols layer), or on a screen that is not the live slideshow or that lacks both layouts. Settings, welcome, and setup stay put. The slideshow, including a bar or chip that has both layouts, may turn. Touch uses `pf_app_touch_rot` (R0, R90, R180, or R270). Turning the glass does not rewrite `orientation.txt`. Screen 30 reads `Automatic` while `enabled=1`. The live unavailable note is hidden only when a device is present. `--screen` still draws it.

Auto brightness (pref 0) samples the light `in_voltage0_raw` about once a second from the UI pump. There is no light sensor thread. The day curve is monotonic across raw 0..63. Raw 0 is 10% and raw at or above 57 is 100%. Below 57 the percent is `10 + raw * 90 / 57`. On a 10-step backlight, 10% is level 1 and 100% is level 10 (`percent * max / 100`, with 100% forced to max). Night clamps that result to 8–35%. The pump keeps a median of the last five good samples, then an EMA of one quarter on the raw value, and publishes a new percent only when it moves by 4 points or more. One failed read keeps the published percent. Five failed reads in a row publish the no-reading percent. Low, Medium, and High ignore the sensor and the night clamp: 40%, 70%, and 90%.

Power key (`pf_power_event`, `pf_power_tick` in `input/input.c`, device `axp20x-pek`, `EV_KEY` / `KEY_POWER`): release before 1000 ms is short, `pf_app_power(1)` blanks or unblanks via sysfs. Held to 1500 ms is long, `pf_app_power(2)` opens `12-power-menu` while the key is still down. A release from 1000 ms up to but not including 1500 ms is `PF_PWR_DEAD` and does nothing. The release after a long press is not a second action. A long press while the panel is blank unblanks, then opens 12. A short press while 12 is open is Cancel. 12 closes itself 30 s after it was shown, unless a restart or power-off request is still in progress.

## Exit codes and signals

`platform/fbdev_main.c` `main`. Every fatal path logs one stderr line, then exits with that code. Usage prints the parser error. Codes 2, 3, and 4 use `pf_exit_line` in `platform/supervise.c`. Code 5 uses the watchdog's own line when it has one, and `pf_exit_line` otherwise. Code 6 is the single-instance refusal: the busy line is `pf_exit_line`, and any other lock error is `pf1007: ui lock refused`. `main` returns that code and does not log a second line. A refusal does not open `/dev/fb0`, an input node, or the dev-hook socket. Nothing is drawn to `/dev/fb0`. There is no reboot-requested exit code. Reboot, poweroff, and rollback are the files in Privileged requests. A missing acknowledgement stays on the screen.

| code | when | stderr | supervisor |
|---:|---|---|---|
| 0 | `--list-screens` | none | Not a failure. Does not touch the ready file. Does not start the fetcher or the clock runner. |
| 0 | `SIGTERM` or `SIGINT`. Stop the watchdog, `pf_app_shutdown` joins the photo worker, `pf_synology_service_stop` joins the fetcher, `pf_supervise_shutdown` drops the heartbeat file, `pf_ready_on_exit`, then return that code (0 unless a touch reopen already failed). | none | Not a failure when the code is 0. `Restart=on-failure` must not count exit 0. |
| 1 | `pf_cli_parse` failed. | `pf1007: <error>` | Failure. Ready file not removed (the process never took the fb). |
| 2 | Config directory exists but cannot be opened (`EACCES`, `EIO`, `ENOTDIR`, or `pf_config_debug_unreadable`). A missing directory is first boot (SPEC T5, screen 01), not this code. | `pf1007: config unreadable` | Failure. |
| 3 | `lv_linux_fbdev_create` or `set_file("/dev/fb0")` failed, or `PF_FAULT_DISPLAY`. | `pf1007: /dev/fb0 unavailable` | Failure. Ready file not removed. |
| 4 | Touch node missing at start, or a later reopen fails, or `PF_FAULT_TOUCH`. | `pf1007: touch open failed` | Failure. |
| 5 | Fatal internal. Watchdog: main-loop stamp or a worker stamp older than 10 s, or a UI lock that waited 1 s. Also `PF_FAULT_INTERNAL`, or the supervise object failed to start. A fatal return after the fetcher started joins that thread first. | one of the lines below | Failure. The watchdog thread `fflush`es and `_exit(5)` so the code is the process status. `_exit` closes the single-instance lock. |
| 6 | Another `pf1007-ui` holds `/run/pf1007/ui.lock`, or the lock cannot be taken (missing `/run/pf1007`, symlink, wrong owner, not a regular file, or any other open error). The path ignores `PF_RUN_DIR`. A busy lock is retried for about 3 s. | `pf1007: another pf1007-ui is running` when the lock is busy. `pf1007: ui lock refused` otherwise. One line. | Failure. Count it. The process has not opened the framebuffer, an input node, or the dev-hook socket. |

Code 5 lines, one each: `pf1007: main loop heartbeat stale`, `pf1007: worker heartbeat stale`, `pf1007: worker lock timed out`, and `pf1007: fatal internal error` when no more specific line applies.

`SIGTERM` and `SIGINT` use `sigaction` without `SA_RESTART` (`on_quit` sets `g_quit` and returns). The handler does no other work. `poll` and `usleep` on the main thread use a timeout of at most `PF_POLL_CAP_MS` (1000). A signal during `pf_app_boot_begin` / `pf_app_boot_finish` is noticed at the `while (!g_quit)` test. Boot itself does not poll. After the flag is seen the main thread finishes any atomic write already in progress (`EINTR` retries the write), stops the watchdog, joins the photo worker, joins the fetcher, unlinks the heartbeat file, unlinks the ready file, and returns 0. That stop is within 1 s: the wait is capped at 1 s and is interrupted, and the worker is signaled rather than left in `pthread_cond_wait`.

`SIGHUP` is not caught. The default kills the process, the ready file can remain, and the supervisor counts a failure. The next start that opens `/dev/fb0` unlinks that file (`pf_ready_on_exit` after a successful `set_file`), including a `--screen` run. The same start unlinks a stale heartbeat and a stale healthy file (`pf_supervise_clear_files`).

`SIGKILL` and a crash leave the ready file. It is stale until the next successful fb open. The supervisor should treat a ready file whose `pid=` is not the live `pf1007-ui` as stale, and should not treat "file missing" during B0/B1/B2 as unhealthy. The file is written only after handoff, and only once the main loop is servicing input.

Simulator (`platform/sim_sdl.c`): 1 on bad arguments or if the SDL window fails, 0 on `--list-screens`, otherwise an infinite loop. No signal handler. No ready file, no heartbeat, no watchdog, no fetcher. Its poll timeout is still capped at 1 s (`pf_poll_bound_ms`).

Prescaler: see Binaries. Not supervised.

Timeset codes are in Clock. The fetcher thread has no exit code of its own.

Quick restarts are a different counter from the supervisor. `<config>/ui/quick_restarts` is written by `pf_boot_quick_begin` at splash start (`platform/boot.c`). `pf_quick_step` starts a new chain when `splash_ms` is missing, when `CLOCK_REALTIME` went backward, or when the gap is greater than 30000 ms. Otherwise it increments. `upgrade_available` non-zero does not increment and does not arm the clear. Count `>= 3` makes the splash land on screen 11 (`pf_boot_landing` from `leave_splash` when `g_boot_recovery`). `pf_boot_quick_clear` runs from `pf_app_idle` once `CLOCK_BOOTTIME >= 30000`, including after handoff, and only when this process armed the counter (`g_quick_armed`, set in `pf_app_boot_begin` when `upgrade_available` is 0). `pf_app_test_launch` does not arm it, so screenshots and asan do not write the file. This is not U-Boot bootcount and not `fw_printenv`.

Supervisor, SPEC §17.8 and §17.11 item 6, owned by PF1007 Frame. This repo does not install the unit. The unit should be `Restart=on-failure`, `RestartSec=1`, `StartLimitBurst=3`, `StartLimitIntervalSec=60`, `StartLimitAction=reboot`. Exit 0 must not increment that counter. Exits 2, 3, 4, 5, and 6 must. A worker that dies or stops stamping is fatal (exit 5). This process does not replace that worker in place.

## Ready signal

The ready file is the signal that the first real frame is on screen and the main loop is servicing input. Heartbeat and healthy are separate files, below. There is no sd_notify. The fetcher does not write a ready file. Its status is `synology.state`.

| | |
|---|---|
| path | `$PF_RUN_DIR/pf1007-ui.ready`, or `/run/pf1007/pf1007-ui.ready` |
| writer | `pf_ready_on_present` in `platform/ready.c`, called from `frame_flush` after `lv_display_flush_ready` |
| when | once, on the first present after handoff, and only after `pf_ready_set_servicing(1)`. The frame main loop sets that at the start of the input loop, then calls `pf_ready_on_present`. `set_servicing` itself does not write. A present during `pf_app_boot_finish`, before that loop, does not write. `pf_app_past_splash` (`ui/app.c`) is `g_boot_ready && !g_splashing`. `leave_splash` clears the splash and sets `g_boot_ready` before `go`, so the first servicing present of 01, 11, 20, or 20e writes it. B0, B1, and B2 do not. |
| bytes | `pid=<pid>\nmono_ms=<CLOCK_MONOTONIC ms>\nbuild=<git sha>\n` |
| build | `-DPF_BUILD_SHA=` from `git rev-parse HEAD` (`Makefile` `PF_BUILD_SHA`). `unknown` if git is missing. Passed into the frame docker build with `-e`. |
| atomic | temp `.<name>.tmp.<pid>` in the same directory, mode 0644, fsync, rename, fsync the directory. The UI does not create the directory. A missing directory logs `pf1007: ready file not written` once and the next present retries. |
| second present | does not rewrite. `mono_ms` stays the first value. |
| clean exit | `pf_synology_service_stop` joins the fetcher, `pf_timesync_service_stop` joins the clock runner, `pf_supervise_shutdown` unlinks the heartbeat, then `pf_ready_on_exit` unlinks the ready file. A missing file is success. |
| `--screen` | `pf_ready_set_dev_only(1)`. Never written. A stale file is still removed after `/dev/fb0` opens. |
| screenshots, sim, asan | `platform/ready.c` is not in `SCREEN_SRCS`, `SIM_SRCS`, or `ASAN_SRCS`. `#ifdef PF_SCREENSHOTS` in `pf_ready_on_present` returns 0 if that file is ever compiled into a screenshot. |
| stock flush | if `map_fb` fails, `frame_flush` is not installed. `platform/fbdev_main.c` calls `pf_ready_on_present` after `pf_app_boot_finish` (servicing still 0, so that call does not write) and from the input loop. |
| `$NOTIFY_SOCKET` | not supported |

Tests in `test_ready` (`tests/test_main.c`): dev-only writes nothing; `past_handoff` 0 writes nothing; servicing 0 writes nothing; the first present with servicing 1 writes once with this pid, a `mono_ms`, the build sha, and mode 0644; the second call keeps the same bytes, inode, and mtime; exit removes the file; a failed write retries; `platform/headless.c` and `platform/sim_sdl.c` do not mention `pf_ready`; the screenshot and asan binaries do not contain `pf1007-ui.ready` or `pf1007-ui.heartbeat`.

## Heartbeat

The main loop is the only writer. `pf_supervise_pump` in `platform/supervise.c` runs at the start of each input-loop turn and again after `pf_app_idle`.

| | |
|---|---|
| path | `$PF_RUN_DIR/pf1007-ui.heartbeat`, or `/run/pf1007/pf1007-ui.heartbeat` |
| period | `PF_HEARTBEAT_MS` (5000). The file is rewritten when the monotonic stamp has moved at least that far, and on the first pump. |
| bytes | `beat=<counter>\nmono_ms=<CLOCK_MONOTONIC ms of this rewrite>\nboot_ms=<CLOCK_BOOTTIME ms of this rewrite>\n` |
| memory stamp | every pump, including pumps that do not rewrite the file. `CLOCK_MONOTONIC`. The watchdog reads this, not the file. |
| block hook | `pf_supervise_test_block` freezes the pump. The file and the memory stamp both stop. Production does not set it. |
| clean exit | `pf_supervise_shutdown` unlinks the file. A missing file is success. |
| next start | `pf_supervise_clear_files` unlinks it before the loop. |
| `--screen` | the loop still heartbeats. Ready and healthy stay unwritten. |
| missing directory | the memory stamp still advances. The process does not exit. |

## Healthy

Frame's 2-minute boot commit reads this file. This repo does not set `upgrade_available=0` and does not reset bootcount. Those stay on the commit script.

| | |
|---|---|
| path | `$PF_RUN_DIR/pf1007-ui.healthy`, or `/run/pf1007/pf1007-ui.healthy` |
| when | once, when the ready file is already up and pumps have continued for `PF_HEALTHY_MS` (120000) of `CLOCK_BOOTTIME` measured from the boot time of the pump that first saw ready, and no watchdog trip has been recorded. A monotonic gap greater than `PF_WATCH_STALE_MS` (10000) records a trip. After a trip this process does not write the file. |
| bytes | `boot_ms=<CLOCK_BOOTTIME ms>\nbeat=<counter>\n` |
| clean exit | the file is left in place. The heartbeat file is removed. |
| next start | `pf_supervise_clear_files` removes it. A new 120 s window starts with the new process. |
| before ready | not written. B0, B1, and B2 do not create it. `--screen` does not create it. |

## Watchdog

One thread, started from `platform/fbdev_main.c` after the framebuffer and the touch node are open and after boot has finished. Tick `PF_WATCH_TICK_MS` (200), on a `CLOCK_MONOTONIC` condition wait so the thread itself is bounded. The fetcher is a different thread (`pf_synology_service_start`). The watchdog does not join it.

The stale limit is `PF_WATCH_STALE_MS` (10000), strictly greater-than. It sits well above the worst legitimate main-thread stall in `docs/LATENCY.md`: a naive rotated blit at 233 ms, a device rotate-and-copy at 82–99 ms, and a rendition decode (off the main thread) at 29–59 ms. 10 s is about 40 times the 233 ms anchor. The main loop's poll and `usleep` are capped at 1 s. UI-side worker locks use `pthread_mutex_timedlock` of 1 s (`CLOCK_REALTIME`); a timeout sets the wedged flag and the watchdog exits 5 with `pf1007: worker lock timed out`. The photo worker stamps liveness on entry, after a decode, and every 2 s while idle (`pthread_cond_timedwait` on `CLOCK_MONOTONIC`). A dead or hung worker is exit 5 (`pf1007: worker heartbeat stale`). It is not restarted in this process.

A memory stamp that was never written (`last_mono < 0`) is not stale: the watchdog does not fire before the first pump. `request_stop` is checked before `_exit`, so a `SIGTERM` that wins the race is exit 0 rather than exit 5. The main thread calls `pf_supervise_request_stop` before `pf_app_shutdown` joins the photo worker, `pf_synology_service_stop` joins the fetcher, `pf_timesync_service_stop` joins the clock runner, then `pf_supervise_shutdown` joins the watchdog.

`platform/supervise.c` is linked into `pf1007-ui` and `pf1007-test` only. Screenshots, the simulator, and asan do not link it. Tests: `test_exit_codes`, `test_sigterm_join`, `test_ready`, `test_heartbeat`, `test_watchdog`, `test_healthy`, `test_quick`, `test_single`.

## Single instance

`pf_single_acquire` in `platform/single.c` runs from `platform/fbdev_main.c` after `--list-screens` returns and before `pf_dev_hook_ui_prepare`, the framebuffer, touch, and the dev-hook socket. `--list-screens` does not take the lock and does not open a device. Frame and frame-dev share that `main`. The host simulator, screenshots, and asan do not link `platform/single.c`. They do not open `/dev/fb0`.

| | |
|---|---|
| path | `/run/pf1007/ui.lock`. This path ignores `PF_RUN_DIR` and the ready directory. The UI does not create `/run/pf1007`. A missing directory is a refusal (fail closed, exit 6) before the framebuffer opens. |
| open | `O_RDWR\|O_CREAT\|O_CLOEXEC\|O_NOFOLLOW`, mode 0600. `fstat` refuses a descriptor that is not a regular file or whose owner is not the effective uid. |
| authority | `flock(LOCK_EX\|LOCK_NB)`. After the lock is held, the file is truncated and `pid=<pid>` is written for diagnostics. A leftover file with a dead pid does not block: the kernel drops the flock when the holder dies. |
| busy | `EWOULDBLOCK` retries for 3000 ms (50 ms sleeps, `CLOCK_MONOTONIC`), then one line `pf1007: another pf1007-ui is running` and exit 6. |
| other errors | symlink, wrong owner, not a regular file, or an open failure: one line `pf1007: ui lock refused` and exit 6. The target of a symlink is not written. |
| fd | kept open for the process lifetime. `_exit` and process death close it and drop the flock. |

The lock does not follow `PF_RUN_DIR`. A dev UI launched with `PF_RUN_DIR=/tmp/pf1007-run` and the installed UI both take `/run/pf1007/ui.lock`, so only one of them runs. Ready, heartbeat, healthy, and the hook socket still follow `PF_RUN_DIR`. The acquire stays before the dev hook, the framebuffer, and input, so a refusal opens none of those. `/run/pf1007` must already exist. The UI does not create it and does not mkdir on failure.

`flock` on the `/dev/fb0` descriptor is not a second lock. It would start only after open, `map_fb` closes that descriptor after `mmap`, and LVGL opens `/dev/fb0` on its own fd. A fixed path taken before any device open covers a process that never reaches the framebuffer. Host tests must not open `/dev/fb0`.

`pf_single_test_set_lock_path` exists only in `PF_TEST` builds. Shipping `out/frame/pf1007-ui` and `out/frame-dev/pf1007-ui` have no `pf_single_test_` or `pf_fbdev_test_` symbol or string. Both contain the literal `/run/pf1007/ui.lock`.

After the first pump, a main-loop stamp older than 10 s makes the in-process watchdog `_exit(5)`. That closes the lock fd before the supervisor's wait returns. The supervisor then sleeps 1 s and starts the replacement. The 3 s retry covers that overlap. The watchdog reads the in-memory stamp, not the heartbeat file. A stamp that was never written (`last_mono < 0`) is not stale, so a hang after the lock is taken and before the first pump is not ended by the watchdog.

If the watchdog thread itself is wedged, or the process cannot run that thread, `_exit` does not happen and the flock stays. The stage2 loop used to block inside `su`, so it never reached the next start. `tools/frame/pf-standalone.proposed.sh` backgrounds that `su` and:

- Before each start, if `/run/pf1007/ui.lock` is a regular file and not a symlink, the script `stat`s that inode and finds the `FLOCK` `WRITE` entry in `/proc/locks` with the same `major:minor:inode`. It does not trust the `pid=` line. The holder is killed only when `readlink /proc/<pid>/exe` is exactly `/usr/bin/pf1007-ui` or that path plus ` (deleted)`, and the real uid (the first field of `Uid:`) is `UID_` (1007). A descendant of the supervisor's `su` child, or a process in that child's process group, is preferred when it also matches. Exe and uid are checked again immediately before `kill -9`. The only log line is `ui lock: kill stale holder pid=<pid> t=<uptime>` in `/data/log/ui.log`.
- About once a second, once that child has been alive for at least 60 s, the same kill runs when the heartbeat is stale. `boot_ms` in the heartbeat file is `CLOCK_BOOTTIME` whole seconds compared to `/proc/uptime`. A gap greater than 30 s is stale. `mono_ms` stays in the file and is not compared to uptime. A missing heartbeat, or a file with no usable `boot_ms`, is unknown until 120 s after the child started, then stale. Millisecond arithmetic overflows a 32-bit signed shell at about 24 days. The in-process watchdog still uses `CLOCK_MONOTONIC` and does not read this file.
- A holder that dies releases the flock. A holder that cannot be killed makes the new UI exit 6 within about 3 s. Three of those inside 60 s still reboot. A kill about once a minute does not by itself trip that limit.

Frame must create `/run/pf1007` mode 0700, uid 1007, before any UI starts, including a dev binary. Count exit 6 as a failure. Apply `tools/frame/pf-standalone.proposed.sh`. Do not `SIGSTOP` a UI: that holds the flock and stops the watchdog. `pf_single_test_*` is compiled only with `PF_TEST` and is absent from `out/frame/pf1007-ui` and `out/frame-dev/pf1007-ui`.

## Privileged requests

The UI stays unprivileged. It never calls `reboot(2)` and never calls `setuid`. It execs `pf1007-timeset` for the clock. That binary is setuid-root and keeps only `CAP_SYS_TIME`. The UI never writes the U-Boot environment. The only root-capability helper is `pf1007-timeset`, and its only capability is `CAP_SYS_TIME`. Reboot, power off, and switching to the previous slot go through one file the Frame root daemon watches. There is no listening socket and no UNIX socket for this. Factory reset is not a daemon verb: the UI erases its own files, then sends `reboot`. Reboot and poweroff in the stage2 proposal must be `reboot -f` and `poweroff -f` after `sync`, because a plain `reboot` or `poweroff` under this init does nothing on the device.

`pf_priv_request` in `platform/priv.c` writes `$PF_RUN_DIR/priv-request` (default `/run/pf1007`, override `pf_priv_set_dir`). A missing directory is an immediate failure. The UI does not create it. The write is a temp file in that directory (`O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC`, mode 0644), fsync, rename, fsync of the directory. The body is:

```
id=<unsigned>
verb=reboot|poweroff|rollback
slot=a|b
```

The stage2 proposal reads `priv-request` as the UI user: `timeout 2`, `su` with the quoted `"$WANT_USER"` argument, a fixed `-c` literal `exec head -c 256 -- "$0"`, and pipefail. It accepts the file only when it is a regular non-symlink, owned by that uid, and at most 256 bytes. A larger file is rejected, not truncated. A failed check writes no ack and does not reboot or power off.

`slot` is present only for `rollback`, and only `a` or `b`. Ids start at 1 and increase. One request at a time. A new request replaces the file and uses a new id. The UI then polls `priv-ack` until the same id has `result=ok`, or a different `result` for that id, or 5000 ms of `CLOCK_MONOTONIC` have passed. An ack whose id does not match is ignored. On success the UI stays on the busy line until the daemon reboots or powers off. On failure it shows the line in the table below and leaves a way back (Cancel on 12 and 11, Back on 35).

| verb | who acts | what the daemon does |
|---|---|---|
| `reboot` | Restart, and the reboot after a factory reset | Reboot. Does not erase. The UI has already called `sync`. |
| `poweroff` | Hold to turn off, 2 s, on 12 and on 35 | Stop the fetcher, unmount, then the PMIC. The UI has already called `sync`. |
| `rollback` | Hold to go back, 2 s, only when `ui/other_slot` is valid | Set the other boot slot, then reboot. Does not change the config partition. The UI does not run `fw_setenv` or `fw_printenv`. |

| screen | action | busy line | failure title | failure body |
|---|---|---|---|---|
| 12, 35 | Restart, tap | Restarting… | Couldn't restart | Nothing was changed. |
| 12, 35 | Hold to turn off, 2 s | Turning off… | Couldn't turn off | Nothing was changed. |
| 11 | Hold to reset, 3 s | Resetting… | Couldn't reset | Nothing was changed. If the new config is already durable: The reset is saved. The frame did not restart. Hold to restart sends `reboot` only. |
| 11 | Hold to go back, 2 s | Restarting… | Couldn't go back | Nothing was changed. |

An early release under 500 ms shows "Keep holding…" and sends nothing. A release from 500 ms until the hold completes sends nothing. Screen 11 cancels 60 s after the last touch. That is the same path as Cancel. Opened from 35, both return to 35. Opened from the splash, both continue a normal boot. After a durable reset, Cancel opens 01.

Erase (`platform/reset.c`), in the UI's own directories, before the reboot request. Order: write `ui/reset.pending`, write the new config atomically, delete files, `sync`, unlink the marker, `sync` again. A power cut leaves either the old config or the new one. Secrets are unlinked, not overwritten. The next boot calls `pf_reset_resume` before it reads `setup_done`. Resume finishes the marker and does not send a second reboot.

Checkbox off keeps every source, its share link, password, and pin, and the photo cache. It removes Wi-Fi networks and passwords (`wifi.txt`, `secrets/wifi.conf`, `secrets/wifi`, `secrets/wifi-*`), preferences, theme, brightness, `orientation.txt`, and `setup_done`. Checkbox on also empties `sources.txt` (the file stays, so init does not seed a source), unlinks every secret and pin, removes `synology.state`, and deletes the children of the photo directory and of `cache/`. It does not remove `photo_dir`, `ui/other_slot`, `ui/quick_restarts`, `ui/upgrade_available`, or the photo directory itself.

"Go back to the previous version" is on screen 11 only, and only when `ui/other_slot` says the other slot is valid. The confirm is that same screen: no checkbox, title "Go back to the previous version?", body "Use this if the frame stopped working after an update. Your photos, sources and settings stay.", and "Hold to go back" (2 s). Cancel of that confirm, including after a failed acknowledgement, returns to the reset form. When the other slot is not valid the line is not shown. The footer stays where the layout put it. `--screen` always draws the line, because that path does not read the slot file.

| action | today | contract |
|---|---|---|
| blank / unblank | `pf_app_power(1)` writes sysfs. Direct. | stays direct |
| open 12 Power | `pf_app_power(2)` | UI only |
| power off (`pm.off`, `rr.off` hold) | `pf_priv_request` verb `poweroff` | daemon unmounts and powers off |
| restart (`pm.restart`, `rr.restart`) | `pf_priv_request` verb `reboot` | daemon reboots |
| factory reset (`rec.reset` hold, SPEC §13.2) | `pf_reset_run`, then verb `reboot` | not a daemon verb |
| previous slot | `pf_priv_request` verb `rollback` and `slot` | daemon sets the boot slot, then reboots |
| set time | exec `pf1007-timeset`. Not a request file. The Wi-Fi join path's `pf_sntp_gate` returns 1 and does not step the clock. | stays the helper |
| Wi-Fi creds | frame: one apply, `secrets/wifi.conf` then touch `wpa-reapply` (`backend/wpa_ctrl.c`). The UI never calls `add_network`, `select_network`, or `reconfigure`. Fake: `secrets/wifi-<id>` and `wifi.txt`. | Not a privileged verb. Never `SAVE_CONFIG`. |
| DHCP | none in the UI | root `wpa_cli -a`. No UI request. |
| backlight | sysfs | stays direct |

This tree listens on nothing. The frame build's wpa client is two connected `SOCK_DGRAM` sockets (`SO_ACCEPTCONN` is 0). The command socket is bound at `/run/pf1007/wpa/<pid>-<seq>` and is used only for a request and its reply. The monitor socket is a second datagram and is the only one that sends `ATTACH`. Unsolicited `<N>` lines on the command socket are discarded. That is the wpa client protocol, not a service. The fetcher opens outbound sockets only. `tests` do not open `/dev`. The photo-directory `inotify` fd is not a service socket. Screenshots, the simulator, and `pf1007-test` link `backend/backend_fake.c`, whose `be_wifi_fd` and `be_wifi_mon_fd` are -1. The frame binary links `backend/wifi_wpa.c` instead.

## wpa_supplicant

Implemented for the frame build. `Makefile` `FRAME_APP_SRCS` drops `backend/backend_fake.c` and links `backend/share_secret.c`, `backend/source_live.c`, `backend/wpa_ctrl.c`, `backend/wifi_wpa.c`, and `backend/network.c`. Screenshots and the simulator keep the fake. `pf1007-test` and asan keep the fake unless `be_source_test_use_live` is on. `backend/backend_stub.c` is still compiled by `make test` and is not linked.

Frame's side, binding 2026-10-19:

- `wpa_supplicant` runs without `update_config`. The client refuses `SAVE_CONFIG` (`q_push` in `backend/wpa_ctrl.c`).
- At start, init generates the RAM wpa config from `/config/secrets/wifi.conf`. The boot config builder is `wpa-gen` (PF1007 Frame init; the reviewed copy in `tools/frame/wpa-gen.sh` includes the bad-header refusal, hash in `tools/frame/WPA-GEN.md`). It validates every network block and emits only blocks that pass. A failing block is logged and skipped. A passphrase is rejected and is never copied.
- Control socket: `ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007`. Default path `/run/wpa_supplicant/wlan0`. Override with `PF_WPA_CTRL`. The client reads `STATUS` and monitor events on that socket.
- One apply path. A connect writes `/config/secrets/wifi.conf` and touches `/run/pf1007/wpa-reapply`. Frame's watcher reconfigures from that file. The UI never calls `add_network`, `select_network`, or `reconfigure`.
- The UI binds two connected datagrams under `/run/pf1007/wpa/` (`PF_RUN_DIR` overrides `/run/pf1007`). Stage2 creates that directory mode 0700 (`chmod 700` in `tools/frame/pf-standalone.proposed.sh`). If it already exists, the client opens it with `O_DIRECTORY|O_NOFOLLOW`, checks the owner is this process, and `fchmod`s it to 0750. A symlink or another owner leaves the client down. Neither socket is listening. The command socket answers only the matching request. The monitor socket sends `ATTACH` and receives events. `pf_app_wpa_fd` and `pf_app_wpa_mon_fd` are in the frame and simulator poll sets (`platform/fbdev_main.c`, `platform/sim_sdl.c`). The fake returns -1 for both, so those builds add no fd.
- If `/run/pf1007` is missing, the client stays down and retries every 2 s. The UI does not create `/run/pf1007` or `/config`.

`wifi.conf` (the frame build writes it; the fake does not):

- Path `/config/secrets/wifi.conf` (`PF_CONFIG_DIR` or `/config`). Mode 0600. Owner is the UI uid. Directory mode 0700. The UI caps the file at 4 KiB: `store_saved`, `load_saved`, and `backend/wifi_saved.c` each use a 4096-byte buffer. A write that does not fit fails and leaves the previous file. A read keeps at most 4095 bytes and a NUL. `wpa-gen` still refuses input larger than 8 KiB.
- `psk` in `wifi.conf` is 64 lowercase hex digits. A 64-hex entry is stored unchanged. An 8–63 printable ASCII passphrase is stored as PBKDF2-HMAC-SHA1(passphrase, raw SSID bytes, 4096, 32). `ssid_hex` is the lowercase hex of the SSID octets. `key_mgmt` is exactly `NONE` or exactly `WPA-PSK`. Anything else is rejected before the file is written. Passphrase and derived-key buffers used to build the saved `psk` are wiped with `mbedtls_platform_zeroize` after the write. A command the client still sends is logged as `pf1007: wpa <command>`. If that text contains a `psk` or `sae_password` argument, the argument is replaced by `<redacted>`. The reply is logged as `pf1007: wpa OK`, `FAIL`, or `value`.
- Write with `pf_config_write(..., secret=1)`: temp, fsync, rename, fsync the directory. Mode 0600. Then touch `/run/pf1007/wpa-reapply` (create or update mtime). Order is rename, then touch. The touch opens with `O_CREAT|O_WRONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK` and `fstat`s; a symlink or anything that is not a regular file is closed and the touch fails. The file is created mode 0644. `touch_reapply()` writes either one line `ssid_hex=<lowercase hex of 1..32 SSID octets>` or leaves the file empty. The watcher accepts those bytes with or without one trailing newline. Any byte after the first newline is not a marker. It is empty on `revert_join` (failed join, timeout, cancel, or wrong-password restore) and on forget, when a connect changes the `psk` or `key_mgmt` of an existing entry for that SSID, and when the `chosen=1` block changes while that SSID is already `COMPLETED`. It does not hold the passphrase or the PSK. The watcher skips reconfigure only when the marker hex equals the hex of the SSID currently associated with `wpa_state=COMPLETED`. Otherwise (no marker, malformed, or a different SSID) it reconfigures. An empty marker on a chosen-block change is what makes that reconfigure happen: the skip must not hide the new priority. A same-SSID rejoin whose chosen block did not change still writes the marker, and the watcher skips. Frame's root watcher polls that path's mtime once a second (this busybox has no `inotifyd`), at most one reapply per 5 s, regenerates the RAM config with `wpa-gen`, logs its exit code, and reconfigures wpa. On exit 2 it does not reconfigure (the previous config is still in place); exit 0 with no `network=` block (`wifi.conf` holds 0 networks after a revert or a forget) reconfigures to the empty config, then lists networks, and runs `remove_network all` if the reply is not OK or any network remains (no disconnect), while exit 1 (input refused) keeps the live config with no reconfigure even if the output still has network= blocks (a trusted previous output kept by wpa-gen), logged as `reapply: wpa-gen rc=1; live config kept`, and exit 3 with no usable block keeps the live config as before so a bad file does not drop a working link. That watcher is Frame init. The stage2 proposal is `tools/frame/pf-standalone.proposed.sh` (one file, one installed sha256, in `tools/frame/WPA-GEN.md`). The pinned extract is `tools/frame/pf-standalone-reapply.sh`. `tools/frame/pf-standalone-reapply.proposed.sh` is a pointer, not a second copy. `wpa-gen` validates every block and emits only the hex fields below. A passphrase is rejected and is never copied. This supplicant has no ASCII-passphrase support, so a passphrase in the RAM config is rejected and the frame does not rejoin after reboot.
- If the touch fails, the creds stay saved and the next boot loads them. The UI logs `pf1007: wpa-reapply not touched` once and does not report the link up.

File format, version line first. One `network` block per saved network. Empty file, or no block, means no networks to the UI. The UI writes `v=1\n` with no block, or removes the file; `wpa-gen` refuses a zero-byte or blank file (exit 1; the watcher keeps the live config and does not reconfigure). A later success replaces the block with the same `ssid_hex`. Forget rewrites the file without that block.

```
v=1
network
ssid_hex=<lowercase hex of the SSID octets>
key_mgmt=WPA-PSK
psk=<64 hex digits>
chosen=1
```

`ssid_hex` is two hex digits per octet so spaces and non-UTF-8 survive. `key_mgmt=NONE` omits `psk` (open network). `chosen=1` is optional and sits after the block is otherwise complete. At most one block carries it: the last successful join. The UI writes it. A failed join restores the previous file, so the previous `chosen=1` (or none) comes back.

The UI writes exactly this format and nothing else. The first line is exactly `v=1`. Each block is the `network` tag, then exactly `ssid_hex`, then `key_mgmt` (`NONE` or `WPA-PSK`), then, for `WPA-PSK` only, `psk` (64 lowercase hex), in that order, then optionally `chosen=1` on one block. There are no other keys, comments, quotes, or blank lines. The proposed `tools/frame/wpa-gen.sh` accepts `chosen=1` and emits `priority=2` on that block. Frame's installed `/usr/lib/pf1007/wpa-gen.sh` (sha256 `af49b041d037e6f954bed0b9e880eb2c8097446d88e53799db18c0829575e22a`, pinned as `tools/frame/tests/wpa-gen/frame-current.sh`) rejects `chosen=` (`wpa-gen skip block 1 unknown or malformed line`, exit 3), so a typed join never loads. Frame installs the proposed file with the stage2 proposal; the set is in `tools/frame/WPA-GEN.md`. `frame_format_ok()` in `tests/test_wpa.c` checks every file the UI writes against it.

`wpa-gen` is the root boot-config builder. It is PF1007 Frame init. The repo carries copies for review: `tools/frame/wpa-gen.sh` is Frame's file plus the bad-header refusal, the refuse path that keeps a trusted output file, and `mv -fT` after the directory check (PF1007 Frame must apply these wpa-gen changes; this repo cannot change the device; hash in `tools/frame/WPA-GEN.md`). Frame's tests in `tools/frame/tests/wpa-gen/` stay pinned except the zero-byte expectation, which is now exit 1. `tools/frame/pf-standalone-reapply.sh` is that reapply watcher extract plus Frame's 2026-10-25 emptyrevert branch and the rc=1 skip (live config kept, no reconfigure, whether or not network= is present; hash in `tools/frame/WPA-GEN.md`). The stage2 proposal that carries the watcher is `tools/frame/pf-standalone.proposed.sh`. `make test` runs them (`tools/frame/tests/wpa-gen/hooks-run.sh`). Source hashes and the SD install set (the stage2 proposal and `wpa-gen.sh` only) are in `tools/frame/WPA-GEN.md`. `make frame` and `make frame-dev` do not copy that set. The same rules apply when the root daemon regenerates the RAM config after `/run/pf1007/wpa-reapply`. Usage: `wpa-gen.sh <wifi.conf> <out.conf>`; on the frame the output is `/run/wpa/wpa.conf` in `/run/wpa` (0700 root).

Input checks, before any block is parsed. A refused input exits 1. A trusted output file is left unchanged: from an lstat, a regular file (not a symlink), owned by the same uid the output directory must have (root on the device), with no group or other access (`(mode & 077) == 0`), no setuid, setgid, or sticky bit (`(mode & 07000) == 0`), and a link count of 1. A hard-linked file is not trusted. A missing output, or an output that is not trusted, is replaced by a header-only config. A directory at the output path, or a failed rename, is exit 2 and that path is not replaced:

- Owner uid: `WANT_UID` is the `pf1007` user's uid from `/etc/passwd`. If there is no such entry, 1007 is used. A non-numeric uid in that entry is refused (`uid-lookup`).
- Precheck on the path: `[ -f ]` and `[ ! -L ]`. A symlink, FIFO, directory, or device is refused here without opening it.
- Then the file is opened once, read-write, on fd 3 (`exec 3<>`). Opening a FIFO read-write never blocks, so a FIFO swapped in after the precheck cannot hang the builder; the fd checks refuse it before any read.
- Every remaining check uses that fd: `/proc/self/fd/3` must resolve to the given path, a regular file (`stat -L`), owner `WANT_UID`, mode exactly 0600, size at most 8 KiB. At most 8 KiB is read (`head -c`).
- A missing `wifi.conf` is not an error: header-only config, exit 0.

Output checks: the output directory must be a real directory (not a symlink) owned by root with no group or other write. The owner and mode check covers only the immediate parent directory of the output path, not its ancestors. The config is written to a `mktemp` file in that directory, `chmod 600`, `sync`. Directory check first, then `mv -fT`, so a directory or a symlink to one that appears after the check is never written into. A symlink to a file at the output or temp path is replaced, never followed. A directory, or a symlink to a directory, is exit 2: that path stays, and nothing is written through it. An `EXIT` trap removes the temp file; `HUP`, `INT`, and `TERM` exit 2.

Exit codes: 0 written (no block skipped), including a missing file and a file whose bytes are exactly `v=1` or `v=1\n` (0 networks); 1 input refused (a trusted output file is kept; otherwise a header-only config is written), including an existing file whose first line is not exactly `v=1` (zero-byte, blank, or any other bytes) and a `v=1` file with no network block and any other bytes; 2 usage, output refused, or write failed: the output path is never touched, so the previous config stays in place; 3 written with at least one block skipped. The reapply watcher logs `wpa-gen rc=<n>` after each run. It has `wpa-gen` write a staging file in `/run/wpa` and renames that file onto the live config only when it accepts the generation or reconfigures. On a keep-live path it deletes the staging file, so the previous live bytes stay. On exit 2 it logs `previous config kept` and does not reconfigure. On exit 1 it keeps the live config with no reconfigure even if the output still has `network=` blocks (a trusted previous output kept by wpa-gen) and logs `reapply: wpa-gen rc=1; live config kept`. Exit 0 with no `network=` block reconfigures only when `wifi.conf` is missing or exactly `v=1` or `v=1\n`; any other such file logs `reapply: wifi.conf invalid; live config kept` and does not reconfigure. Exit 3 with no `network=` block logs `reapply: wpa-gen rc=3; live config kept` and does not reconfigure.

There is one config file, `/run/wpa/wpa.conf`. If `wpa_supplicant` exits on it (for example a block it rejects), init rewrites that same file to its header lines only (no networks) and starts `wpa_supplicant` on it again, so a later reapply or reconfigure reloads the file `wpa-gen` writes.

For each `network` block, in order:

- `ssid_hex` matches `^([0-9a-f]{2}){1,32}$`. Empty, odd length, uppercase, and more than 32 octets fail.
- `key_mgmt` is exactly `NONE` or exactly `WPA-PSK`. `SAE`, `WPA-EAP`, and `WPA-PSK extra` fail.
- `WPA-PSK` has exactly one `psk`, and that `psk` matches `^[0-9a-f]{64}$`. Length 63 or 65, uppercase, a passphrase (8–63 printable ASCII, quoted or not), and a missing `psk` fail.
- `NONE` has no `psk` line. A `psk` line on `NONE` fails the block. Do not emit that `psk`.
- A duplicate `ssid_hex`, `key_mgmt`, `psk`, or `chosen` fails the block.
- `chosen` is optional. The value is exactly `1`. Any other value fails the block (`bad chosen`). The value is not logged.
- At most one block in the file may be `chosen=1`. A second such block refuses the input (exit 1, reason `duplicate-chosen`) and emits no network block.
- Any other key (`scan_ssid`, `priority`, `update_config`, and the rest) fails the block. `priority` in the input is still an unknown line. The output `priority` is written by the builder.
- A value that contains `"`, `}`, `#`, or whitespace fails the block. Do not strip quotes and do not interpret escapes.
- A line inside the block that is not `ssid_hex=`, `key_mgmt=`, `psk=`, or `chosen=` fails the block.

A failing block is not emitted. The builder logs `wpa-gen skip block <n> <reason>` on stderr and continues. `<n>` is the 1-based block index. A first line other than exactly `v=1` is not a skip: the input is refused (exit 1) and nothing from that input is emitted. Two blocks with `chosen=1` are also not a skip: the input is refused (exit 1, `duplicate-chosen`) and no network block is emitted. `<reason>` is one of `bad ssid_hex`, `bad key_mgmt`, `psk not 64 lowercase hex`, `psk with NONE`, `duplicate or missing key`, `bad chosen`, `unknown or malformed line` (an extra key such as `scan_ssid`, `priority`, or `update_config`, or any other line). The log line does not include field bytes. A later valid block is still emitted. Stdout gets one summary line, `wpa-gen: <good> network(s), <skipped> skipped`. A `chosen=1` block is emitted with `priority=2`. Every other block is `priority=1`. No chosen block: every block is `priority=1`.

Lines outside a block are not copied. When a `network` line is present, lines before it other than `v=1` are not copied. A `v=1` file with no `network` line and any other bytes is exit 1. Inside a block a blank line is a malformed line. A stray `update_config=1` is never copied. The builder writes this header itself, exactly (update_config omitted; the build has no config-write support):

```
ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007
country=US
ap_scan=1
```

`country=US` is the regulatory domain for the US-sold frame (channels 1–11, US power limits) and must match `iw reg set US`. The last line of the file is `#wpa-gen <good> <skipped>`.

Emitted blocks contain only the validated fields, written by the builder, never by splicing the source line. A `}` in a field cannot close the block because the value is not copied through. A newline cannot sit inside a line-oriented value. The builder must not splice raw text, so a newline cannot inject a later `network={` line.

For `WPA-PSK` the block is, as written (tab-indented, this order):

```
network={
	ssid=<ssid_hex unquoted>
	key_mgmt=WPA-PSK
	psk=<64 lowercase hex unquoted>
	priority=1
}
```

`priority=2` replaces `priority=1` on the one `chosen=1` block. For `NONE` the block is `ssid`, then `key_mgmt=NONE`, then `priority`, and no `psk` line.

Fixture list (`tools/frame/tests/wpa-gen/hooks-cases/`, expectations in `hooks-expect.txt`). An implementation must accept the two valid blocks and skip every other case. The sample `psk` is `0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef`.

- Valid 64-hex `WPA-PSK`: emit only `ssid`, `psk`, `key_mgmt`, and `priority` (`2` if that block is `chosen=1`, otherwise `1`).
- Valid `NONE` with no `psk`: emit `ssid`, `key_mgmt=NONE`, and `priority`.
- `}` in a field: skip.
- A newline in a field: skip. Do not emit an injected `network={` line.
- A quote, a quoted `psk`, or an embedded `"`: skip.
- An extra key (`scan_ssid` or `priority`): skip, reason `unknown or malformed line`.
- A duplicate `psk`, `ssid_hex`, `key_mgmt`, or `chosen`: skip, reason `duplicate or missing key`.
- `chosen` set to anything other than `1`: skip, reason `bad chosen`. The value is not logged.
- Two blocks with `chosen=1`: refuse the file, exit 1, reason `duplicate-chosen`. No network block is emitted.
- Uppercase hex in `psk` or `ssid_hex`: skip.
- `psk` length 63 and `psk` length 65: skip, reason `psk not 64 lowercase hex`.
- `ssid_hex=abc` (odd length): skip, reason `bad ssid_hex`.
- `ssid_hex` of 33 octets (66 hex digits): skip, reason `bad ssid_hex`.
- Empty `ssid_hex`: skip, reason `bad ssid_hex`.
- `key_mgmt` `SAE`, `WPA-EAP`, and `WPA-PSK extra`: skip, reason `bad key_mgmt`.
- An 8–63 character passphrase: skip, reason `psk not 64 lowercase hex`, and do not copy it.
- A quoted passphrase: skip, reason `psk not 64 lowercase hex`, and do not copy it.
- `WPA-PSK` with no `psk`: skip, reason `psk not 64 lowercase hex`.
- `NONE` that also has a `psk` line: skip, reason `psk with NONE`. Do not emit the `psk`.
- One bad block followed by one good block: emit only the good block, exit 3.
- Existing file whose first line is not exactly `v=1`, or a `v=1` file with no network block and any other bytes: nothing emitted, exit 1. The output is header-only when that path is missing or not trusted; a trusted output file is unchanged. Bytes exactly `v=1` or `v=1\n` are 0 networks, exit 0.
- Missing `wifi.conf`: header-only config, exit 0.
- Symlinked `wifi.conf`, owner not uid 1007, mode not 0600, or larger than 8 KiB: exit 1. The output is header-only when that path is missing or not trusted; a trusted output file is unchanged.
- A symlink planted at the output or temp path: not followed; the output is a new regular file.
- Output directory group- or other-writable: refused, exit 2.
- A FIFO at the `wifi.conf` path, or swapped in after the precheck: refused at once (exit 1), never blocks.
- Exit 2 (output refused, usage): the previous output file is unchanged.
- Non-numeric `pf1007` uid in `/etc/passwd`: refused, exit 1. No `pf1007` entry: uid 1007 is required.

A connect writes the file before it waits, so the watcher can apply that one file. The joined network's `psk` is the 64 hex digits derived for that write. Every other secured block whose `psk` is still a passphrase is converted in that same rewrite. One surrounding pair of double quotes is removed when the stored value has them. The bytes inside are the passphrase. Backslashes stay as passphrase bytes. PBKDF2 then uses that passphrase and the raw SSID decoded from `ssid_hex`. Those other passphrases are not in RAM. Deriving them from the file is what makes the whole file hex-only in one rename. A block that is neither 64 hex nor an 8–63 character printable ASCII passphrase, or whose `ssid_hex` does not decode to 1–32 octets, stops the rewrite. The previous file stays byte for byte and the touch is not sent. A failed join, a timeout, a cancel, or a wrong password restores the bytes from before the attempt, or removes the file when there was none, and touches `wpa-reapply` again. The file left behind matches the previous one. A successful join leaves the written file and does not write it a second time. Forget removes a block and does not derive, then touches `wpa-reapply`. Open networks stay `key_mgmt=NONE` with no `psk` line. `wpa-gen` does not run this conversion. A passphrase left in the file is skipped and is not copied, including before the next connect.

Commands the client sends: `ATTACH` (monitor socket only), `SCAN`, `SCAN passive=1`, `SCAN_RESULTS`, `STATUS`, `GET_CAPABILITY key_mgmt`. It never sends `ADD_NETWORK`, `SET_NETWORK`, `SELECT_NETWORK`, `REMOVE_NETWORK`, `ENABLE_NETWORK`, or `RECONFIGURE`. The file write and the `wpa-reapply` touch are the only apply. `GET_CAPABILITY key_mgmt` on this build looks like `NONE WPA-PSK WPA-EAP SAE` and does not list `WPA-PSK-SHA256`; that bit comes from the scan flags and is used only to classify a row. The client waits for `CTRL-EVENT-CONNECTED`, then `STATUS` with `wpa_state=COMPLETED` for that SSID, then resolv.conf. It also finishes on `CTRL-EVENT-SSID-TEMP-DISABLED`, a 4-way handshake failure, `CTRL-EVENT-NETWORK-NOT-FOUND`, or the 20 s join deadline. Events it reads: `CTRL-EVENT-SCAN-RESULTS`, `CTRL-EVENT-CONNECTED`, `CTRL-EVENT-DISCONNECTED`, `CTRL-EVENT-SSID-TEMP-DISABLED`, `CTRL-EVENT-NETWORK-NOT-FOUND`.

The apply is the file and the touch, sent before the wait, so the watcher is what joins. Screens 04 and 04e still run while that wait is open. `CTRL-EVENT-CONNECTED` moves the attempt to the address wait. `STATUS` must then show `wpa_state=COMPLETED` for that SSID, `/etc/resolv.conf` (`PF_RESOLV_CONF`) must appear or change, and `pf_sntp_gate` (`backend/network.c`) must return. It returns 1. That join path does not step the clock. The clock runner's step path is `pf1007-timeset` (Clock). The fetcher does not query SNTP. `pf_sntp_gate` still returns 1. Then `pf_network_up` once. The file was already renamed and `wpa-reapply` already touched. A failed touch does not call `pf_network_up`. A wrong password, a missing network, a timeout, or a cancel restores the previous file and touches again. When the control socket goes away and comes back, the client reads `STATUS` again. Opening the Wi-Fi list asks for `STATUS` once. If the chosen SSID is already `COMPLETED` on that status, the row shows Connected and a tap on it does not start a join. A saved network that is not associated shows Saved. That row stays tappable. A tap joins it with the stored credentials, through the same chosen block, reapply marker, wait, and rollback as a password join, and does not open the password screen. Settings names the SSID only while status says connected.

Reply timeout is 2 s. A scan reply waits up to 15 s, association up to 20 s, resolv.conf up to 20 s. The pump does not block the UI thread. The UI does not run udhcpc. DHCP stays the root `wpa_cli -a` script.

SAE-only networks are listed disabled ("Not supported yet") and are not tappable. The UI does not send SAE, PSK-SHA256, or management-frame-protection commands. A network that advertises PSK-SHA256 or SAE together with PSK is stored as `key_mgmt=WPA-PSK` and a 64-hex `psk`. A plain WPA2-PSK network is stored the same way. `wpa-gen` emits only `NONE` or `WPA-PSK`. Flags from a quieter BSS are kept when they carry PSK-SHA256 or SAE and the louder BSS does not. A previous scan's flags stay until the next `SCAN_RESULTS`. `CTRL-EVENT-SSID-TEMP-DISABLED` with `WRONG_KEY`, or a 4-way handshake failure, is the wrong-password sentence. A command timeout, a failed write of `wifi.conf`, or the join deadline stays "The network didn't answer". `CTRL-EVENT-CONNECTED` alone does not finish the attempt.

The fake store (`secrets/wifi-<sanitized ssid>` and `wifi.txt`) is not `wifi.conf` and does not touch `wpa-reapply`. N can still place `wifi.conf` by hand before the first boot. A hand-placed block is emitted only when it passes the `wpa-gen` checks above. A hand-placed passphrase is skipped and is never copied. The frame binary writes `wifi.conf` when a connect starts. A successful join leaves that file. A failed attempt restores the previous bytes.

## Fetcher

A thread inside `pf1007-ui` (`pf_synology_service_start`, `svc_main` in `src/sources/synology.c`). Not a separate process (Follow-up 6). Screenshots, the simulator, and tests do not start it. The frame build's `be_source_check_link` runs one `pf_synology_sync_once` on a worker thread (`backend/source_live.c`) and does not write the secret. Add writes `secrets/synology.conf` after that check returns ok. A self-signed certificate is the certificate-failure screen, and Trust does not add a source. Certificate pinning is deferred. Screenshots and the simulator stay on the fake. Tests stay on the fake unless `be_source_test_use_live` is on.

`pf_slide_set_link` (`photo/slide.c`) is the producer of `PF_VIEW_WIFI` (`20w-no-wifi`). The frame UI calls it when `be_wifi_drives_link` is 1, with `sync_ok` 1, so a lost link can show 20w. It does not arm 20s. The fake returns 0, so screenshots, the simulator, and tests do not drive 20w from Wi-Fi. Tests still call it directly (`tests/test_task2.c`, `tests/test_task4.c`). `pf_slide_sync_problem` is the 20s producer (`PF_VIEW_SYNC`, screen `20s-sync-problem`). The frame idle loop calls it from `synology.state` (`pf_status_chip_problem`). A problem waits for the next photo change, shows for 10 s, and will not show again for an hour. Clearing the problem hides the chip immediately and keeps the hour. Wi-Fi still wins while 20w is up. `storage_full`, a missing or corrupt file, and one fresh failure stay quiet. `photo_problem=1`, three recent decode failures, or a known failure with `fail_count` or `sync_fails` at least 2, or `bad_since` at least 30 minutes, arms the chip. Source list and detail screens read the same file for Ready, Syncing, Problem, and storage full.

| trigger | what that thread does |
|---|---|
| process start | the thread starts with the UI, if uid is not 0 |
| no `secrets/synology.conf` | state `need_config`, sleep 5 s, open no socket |
| bad mode or owner | state `bad_config`. Refused when `(mode & 077) != 0` or `st_uid != geteuid()`. Sleep 5 s. |
| each pass | re-read the secret file. A source change is seen on the next pass. No separate "source changed" signal. |
| after a pass | sleep `refresh_s` (default 900, clamped to 1..86400) plus 0..60 s from one random byte modulo 61 (`pf_random`) |
| wrong password | state `wrong_password`. Delay starts at 2 s and doubles, cap 900 s. `backoff_until` and `fail_count` record it. |
| Wi-Fi up | no extra kick. The thread is already looping. `pf_network_up` does not start it. |

Status file `<config>/synology.state`, mode 0600 (`pf_config_write` with `secret=1`). Format from `write_state`:

```
state=%s
backoff_until=%ld
fail_count=%d
skip_n=%d
skip_since=%ld
photo_problem=%d
last_ok=%ld
in_progress=%d
total=%d
syncing=%d
bad_since=%ld
sync_fails=%d
unsupported=%d
```

The first six keys are the contract. Optional keys are appended after `photo_problem`. A file that only has the six still parses. A missing optional key leaves `last_ok` and `bad_since` at 0, `in_progress` and `total` at -1, and the other counters at 0. Unknown `key=value` lines are ignored. `last_ok` is the unix time of the last finished pass with state `ok`, or 0 when there has not been one. `in_progress` and `total` are the copy counts while `syncing=1`. `bad_since` is the unix time of the first counted failure in the current run of problems. `sync_fails` counts those failures. `unsupported` counts HEIC and HEIF bodies skipped in the pass. A complete file is stale when `last_ok` is at least 6 hours before the read, or when `last_ok` is absent and the file mtime is at least 6 hours old. The UI reads this file and does not write it.

`state` is one of `need_config`, `bad_config`, `no_resolver`, `clock_closed`, `wrong_password`, `auth_failed`, `tls_failed`, `unreachable`, `ok`, `cancelled`, `fail`, `not_supported`, `gofile`, `storage_full`, `relay_down` (`pf_synology_state_name`). `fail_count` is the password backoff only. `no_resolver` is the DNS-config failure. `unreachable` is the no-route / connect failure. `relay_down` is a missing relay region or a non-zero `Serv.php` errno. There is no separate "no network" string. A closed clock does not write `synology.state`. The check returns the status and logs `synology clock gate closed`. `bad_since` is not stamped from an untrusted clock. The previous file is left unchanged.

Secret file `<config>/secrets/synology.conf`, mode 0600, owner the UI uid. Keys `share_url` (required, at most 256 characters) and `password` (optional, at most 64, one line). Also `refresh_s`, `ntp`, `allow_public_resolver`, `resolver`. The frame and the fake write this one file when the link check succeeds, and remove it when that source is removed. A failed verification does not create or modify it. `secrets/synology-<id>.conf` is not written. A hand-placed file in this shape still works. A group- or other-readable file is refused before the bytes are read.

Network-up hook: `pf_network_up` in `backend/network.c`. No socket. The frame client calls it from `note_link` once `STATUS` is `COMPLETED`, resolv.conf has appeared or changed, and `pf_sntp_gate` has returned. The creds file was already renamed and `wpa-reapply` already touched before that wait. A failed touch does not call `note_link`. The fake backend does not call it. `svc_main` does not call it. `pf_network_up_count` is for tests.

## Dev input hook

A local unix stream socket that drives the UI through the same tap, text, and power paths as the panel. It is a dev and host tool. `make frame` does not compile it.

`platform/dev_hook.c`, `platform/dev_input.c`, and `platform/dev_hook_ui.c` are not in `FRAME_SRCS`. Each of those files stops the compile with `#error` unless `-DPF_DEV_HOOK` is set. The frame compile line does not pass that define. `tests/check_dev_hook.sh` checks the source list. When `out/frame/pf1007-ui` exists it checks that `nm -a` has no `pf_dev_hook` symbol and `strings` has no `pf1007-dev-hook`. When `out/bin/pf1007-flow` exists it checks that the symbol and the string are present. `make test` passes `--require-dev`, so a missing dev binary fails. A missing frame binary does not fail `make test`. A frame binary `nm` cannot read fails the check.

`tests/check_frame_hook.sh` (`make frame-hook-check`) builds `make frame` and `make frame-dev` when those binaries are missing, then checks them. `out/frame/pf1007-ui` must have no `pf_dev_hook` or other `pf_dev_` symbol, and no `dev-hook.sock`, `pf1007-dev-hook`, `pf_dev_`, or `PF_DEV_SEED` string. `out/frame-dev/pf1007-ui` must have the `pf_dev_hook` symbol and `dev-hook.sock`. A hook object under `out/obj/frame` fails the check.

Build a dev image with the hook:

- `make dev` builds `out/bin/pf1007-flow` with `-DPF_DEV_HOOK`. That path is stable. The binary is the host harness. It is not installed on the device.
- `make sim` compiles the simulator, `platform/dev_hook.c`, `platform/dev_input.c`, and `platform/dev_hook_ui.c` with the same define. The simulator binary is `out/bin/pf1007-sim` and needs SDL. `platform/sim_sdl.c` still creates `out/sim-run` and calls `pf_dev_hook_ui_open`.
- `make frame-dev` builds `out/frame-dev/pf1007-ui` with the frame docker image and the armhf static toolchain. Objects are `out/frame-dev/obj/`. The install manifest does not list it. `make frame` does not build it.
- `make test` builds the same `out/bin/pf1007-flow`.
- `make frame` has no `-DPF_DEV_HOOK`.

Socket: `$PF_RUN_DIR/dev-hook.sock`, mode 0600, one line in and one line out. The simulator creates `out/sim-run` (mode 0700) and sets `PF_RUN_DIR` to that directory when the variable is unset. It does not create `/run/pf1007`. The flow harness sets `PF_RUN_DIR` inside its own `/tmp/pf1007-flow-*` run directory.

Where `SO_PEERCRED` exists, `accept` reads it and closes the new socket when the lookup fails or the peer uid is not the effective uid. The command is not run. The check is on. A build without `SO_PEERCRED` does not add it.

A hook client must run as the UI uid. The on-frame flows harness runs every `hookc` through `su -s /bin/sh` as `PF_FLOWS_UI_USER` (default `pf1007`), the same account `uistart` uses for the dev UI. `accept` closes the socket for any other peer uid, so a client started from the root serial shell gets no reply.

One pump has one `CLOCK_MONOTONIC` deadline, 100 ms from the start of `pf_dev_hook_pump`. That deadline decides whether another line may start. It does not include the action's own run time. After the action returns, the reply's send deadline is the later of the pump deadline and 100 ms from that clock. `poll` on the reply waits only the time still left of the send deadline. `EINTR` from `poll` does not start another 100 ms. `EINTR` from `send` with no byte written is retried at most 8 times, then the write fails. The same pump answers at most 8 replies. Lines already read and not yet answered stay in the buffer for the next pump. A reply that cannot be written before its send deadline closes that client and drops the rest of the buffer: the command has already run, and a client that does not read would stall the UI thread again on every later reply. A slow reader is still bounded by one budget per pump. A slow action still gets its reply.

| command | reply |
|---|---|
| `tap 640 400` | `ok` |
| `text example-pass-123` | `ok` |
| `key POWER short` | `ok` |
| `key POWER long` | `ok` |
| `query` | `{"screen":"01-welcome","key":"up"}` |
| `hold 640 400 2000` | `ok` |
| `hold2 640 399 700 420 3000` | `ok` |
| `fault syno unreachable` | `ok` |
| `fault wifi open` | `ok` |
| `fault wifi joined Smith Home` | `ok` |
| `fault wifi secured Example Net` | `ok` |
| `fault wifi connect ok [MS]` | `ok` |
| `fault clock not_set` | `ok` |
| `fault clear` | `ok` |
| `seed firstboot` | `ok` |
| `seed boothold` | `ok` |
| `seed source synology` | `ok` |
| `seed photo` | `ok` |
| `release` | `ok` |
| `update-state STATE [code] [version] [last_check]` | `ok` |
| `update-state off` | `ok` |
| `update-reboot-fail on` | `ok` |
| `update-reboot-fail off` | `ok` |
| `text` plus more than the queue can hold | `err overflow` |
| `hold` or `hold2` while one hold is active | `err busy` |
| anything else | `err` |

`update-state` overrides the status the UI reads from `pf_update_status` until `update-state off`. `STATE` is `UNSUPPORTED`, `DISABLED`, `UPTODATE`, `CHECKING`, `DOWNLOADING`, `READY`, `INSTALLING`, `FAILED`, or `ROLLED_BACK`. An optional code is a `PF_UPF` name or a decimal 0..27. A token with a dot is the version. The last all-digit token after the code is `last_check` (wall seconds). `update-reboot-fail on` makes `pf_update_request_install` a no-op so the install screen can reach the restart-failed state. `off` restores the request. The release binary has neither command.

`tap X Y` is a layout point of the current orientation, not a raw panel pixel. Landscape is 1280×800. Portrait is 800×1280. `query` reports the live screen: `10` while the settings-hold panel is up, `20d-dark-off-note` while the night note is up, otherwise the live id (`20t` over the slideshow, and so on). `key` is `up` until a power command, then `short` or `long`. On `02-wifi-list`, `02-wifi-list-scanning`, `02-wifi-list-looking`, and `36-settings-wifi` the reply also lists the visible rows in display order: `{"screen":"02-wifi-list","key":"up","wifi":[{"i":0,"ssid":"Example Net","sec":1}]}`. `sec` is 1 for a secured row and 0 for an open row. SSIDs are JSON-escaped. Other screens omit `wifi`. An empty list is `"wifi":[]`.

`text` is the rest of the line. The reply is `ok` as soon as the bytes are queued. The main loop does not sleep. One byte is injected per hook pump, through the on-screen keys. Upper case takes two ticks: `key.shift`, then the letter. A character that is not on the current layer taps `key.symbols` on one tick and retries on the next. The queue holds 256 bytes. A `text` line that does not fit, including what is already queued, replies `err overflow` and leaves the queue unchanged. A bare `text` queues nothing and replies `ok`. Bytes are injected as typed, including UTF-8 bytes. The host flow harness drains the queue before `type_text` returns, so the next tap still follows the typed text. Stopping the hook drops a queue that has not been injected. It does not clear a fault.

`hold X Y MS` presses one logical point and holds it for `MS` milliseconds. The reply is `ok` immediately. Later ticks press that point, keep it down, and release it when the caller's clock has advanced by `MS`. The press also goes through the hook pointer, so a button long-press runs. `hold2 X1 Y1 X2 Y2 MS` presses two logical points for `MS` milliseconds and does not press that pointer. Two contacts on one button do not fire a long-press. `MS` 0 releases on the following tick. Each coordinate must be in -10000..10000. `MS` must be in 0..300000. A bad number replies `err`. A second `hold` or `hold2` before the release replies `err busy`. The frame feeds `pf_app_mt_frame` (the same multi-touch path as the panel). The flow harness passes sim time through the same pump as the frame. This does not sleep on the main loop.

`fault` overrides the source and Wi-Fi boundary in dev builds only. With no fault set, those paths are unchanged. `fault clear` clears the syno, wifi (including a joined SSID and a secured row), and clock overrides, calls `be_wifi_fake_reset` (drops a committed fake link and a pending join), restores the connect delay to 400 ms, and removes `synology.state` when the config directory already exists. The commands do not create a missing config directory. They do not edit `synology.c`.

`fault syno <state>` uses the `pf_synology_state_name` tokens: `ok`, `need_config`, `bad_config`, `no_resolver`, `clock_closed`, `wrong_password`, `auth_failed`, `tls_failed`, `unreachable`, `cancelled`, `fail`, `not_supported`, `gofile`, `storage_full`, `relay_down`. Aliases: `cert_invalid` (tls failure), `self_signed` and `selfsigned` (self-signed result, state file `tls_failed`), `link_expired`, `link_invalid`, and `expired` (auth failure), `no_wifi` (`no_resolver`), `not_set` (clock closed). The link result follows the live mapper: `storage_full` still counts as a successful link and writes `storage_full`; a closed clock returns the clock result and does not write `synology.state`. Any other syno fault writes `synology.state` when the config directory exists. A clock-closed fault wins over a syno fault while it is set. An unknown token replies `err`.

`fault wifi <state>`: `down`, `no_wifi`, and `link_down` force link down; `radio` and `radio_down` fail scan start and report the radio down; `empty`, `none`, and `no_networks` finish a scan with no rows; `open` injects one open AP named `example-open`; `hidden` injects one hidden AP; `no_dhcp` and `no_address` replace a delivered connect result with unreachable (the fake backend's connect call returns that status); `no_ntp` is stored. On the frame it does not by itself change the connect result. The host flow blocks SNTP with `pf_sntp_block`, and a join that ends unreachable while that block is set shows "Can't set the clock". `joined <ssid>` reports link up and that SSID from `be_wifi_status` without a wpa handshake. The SSID is the rest of the line (spaces allowed), 1–32 characters from letters, digits, space, and hyphen. `Smith Home` is the spec example. An empty SSID, a quote, a leading or trailing space, or any other character replies `err`. `secured <ssid>` finishes a scan with exactly one visible WPA2 row. `Example Net` is the spec example. The SSID rule is the same as `joined`. The row is not hidden, so the list keeps it and a tap opens the password screen. `secured` does not clear `joined`, and `joined` does not clear `secured`. Any other `fault wifi <state>` still clears `joined` and also clears `secured`. An invalid SSID replies `err` and leaves both unchanged. `fault clear` clears both. `fault wifi connect ok|wrong|unreachable [MS]` is a separate mode. It does not clear a scan fault or `joined`. `MS` is an optional delay in milliseconds, 0..30000, default 400. A value outside that range, a non-digit, or an extra token replies `err` and leaves the previous mode and delay. While it is set, `be_wifi_connect` and `be_wifi_forget` return without calling wpa_supplicant. Connect stays busy until the delay elapses, so the connecting screen stays up and Cancel can be tapped. `ok` reports link up for the requested SSID after that delay. `wrong` is a wrong password. `unreachable` is no address. Cancel before that finishes drops the pending result and leaves the previous link. On frame-dev, any armed wifi fault also fakes connect and forget when no explicit connect mode is set: `example-pass-123` and an empty password succeed, and any other password is wrong. The host runner does not get that default. `fault clear` drops the connect mode with the other wifi faults.

`fault clock <state>`: `not_set`, `closed`, and `clock_closed` make the next link check return clock-closed without replacing the process clock hooks. `night` is stored. On frame-dev a centre tap while that fault is set shows `20d-dark-off-note` and does not open the day bar. The host flow harness calls `pf_app_test_night_touch` for the same note.

`seed firstboot` sets `setup_done` to 0. `seed boothold` holds the splash on B1 after load finishes, in a dev build only. It does not need a config directory. `release` clears that hold. A two-finger recovery hold still reaches screen 11 without `release`. `seed source none` writes an empty `sources.txt`. Init does not plant a source when that file is missing. `seed source synology` writes one Smith Photos row (`smithphotos`, host `photos.example.invalid`). The share secret stores `https://smithphotos.quickconnect.to/mo/sharing/Xk4pR2mQe`. The parser accepts only `*.quickconnect.to`, and the row owns that secret only when the QuickConnect id equals `smithphotos`. The stored text starts as `smithphotos.example.invalid` and the suffix is rewritten. The row host stays `photos.example.invalid`. `seed photo` prescales `out/test-photos/wide.jpg` into the resolved photo directory as stem `one` with an empty caption date. The directory comes from `photo_dir` (or `/data/photos` when that file is missing). It must already be a real directory owned by the effective uid and not a symlink (`lstat`). A missing directory, a symlink, or a missing jpeg replies `err`. This does not create `/data/photos`. `seed source <token>` writes one row whose id, kind, and title are that token. The token is 1–32 characters from `[A-Za-z0-9_-]`. `err` when the config directory is missing or the write fails. `boothold` does not write config.

`PF_DEV_SEED` is the same seed without a socket. The simulator, frame-dev, and the flow harness apply it after the config directory exists. Unset does nothing. A value that contains a slash, or names an existing file and has no comma or semicolon, is a file of lines. The file is opened with `O_NOFOLLOW`, then `fstat` on that descriptor. A symlink, a non-regular file, a file not owned by the effective uid, or a group- or world-writable file is refused and its bytes are not applied. Each accepted line is `seed ...`, or `firstboot`, or `source <token>`. Otherwise the value is split on commas and semicolons (`firstboot,source none`). A line that cannot be applied does not stop the process. Stopping the hook does not undo a seed.

```
PF_RUN_DIR=out/sim-run ./out/bin/pf1007-sim
printf 'query\n' | nc -U "$PF_RUN_DIR/dev-hook.sock"
printf 'tap 640 400\n' | socat - UNIX-CONNECT:"$PF_RUN_DIR/dev-hook.sock"
printf 'text Smith\n' | nc -U "$PF_RUN_DIR/dev-hook.sock"
printf 'key POWER long\n' | nc -U "$PF_RUN_DIR/dev-hook.sock"
python3 -c 'import socket; s=socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect("out/sim-run/dev-hook.sock"); s.sendall(b"query\n"); print(s.recv(256).decode())'
```

`make dev` then the same socket under whatever `PF_RUN_DIR` that process uses. The flow harness sets `PF_RUN_DIR` inside its own `/tmp/pf1007-flow-*` run directory and removes it on exit, so drive `out/bin/pf1007-flow` only while that directory still exists. The simulator keeps `out/sim-run`.

`make frame-dev` is the same UI as `make frame` (real framebuffer, touch, and wpa) with the hook compiled in. Copy `out/frame-dev/pf1007-ui` onto the frame and run it after `/dev/fb0` is up and the shipped UI has released the framebuffer. Run it as the non-root UI user. `pf_single_acquire` runs before `pf_dev_hook_ui_prepare`. The lock file is always `/run/pf1007/ui.lock` and ignores `PF_RUN_DIR`, so a dev UI and the installed UI cannot both draw. `/run/pf1007` must already exist. A missing directory is exit 6 before the framebuffer opens. Ready, heartbeat, healthy, and the hook socket still follow `PF_RUN_DIR`. With `PF_RUN_DIR` unset, the process prefers `$XDG_RUNTIME_DIR` when that variable is set. The parent must already be a real directory owned by the effective uid, mode 0700, and not a symlink (`lstat`). A bad parent is refused and is not replaced with `/tmp`. When `$XDG_RUNTIME_DIR` is unset, the directory is created under `/tmp`. Either way `mkdtemp` makes `pf1007-run-XXXXXX` at mode 0700, then `lstat` requires a real directory owned by the effective uid and mode 0700. The process sets `PF_RUN_DIR` to that path. Ready, heartbeat, healthy, priv requests, the wpa client directory, and the hook socket all use it. Startup prints the socket path on stderr: `pf1007: dev hook listening on <path>`. A `PF_RUN_DIR` you set must already exist. It must be a directory owned by the effective uid, mode 0700, and not a symlink (`lstat`). A missing directory is not created. The socket is `<that-directory>/dev-hook.sock` (mode 0600). `bind` runs under `umask(077)`. The loop pumps the socket on every iteration. The wait is capped at 80 ms, or 50 ms while a text queue or a `hold` or `hold2` is outstanding, on both frame-dev and the simulator. The shipped frame keeps its 1000 ms cap and does not compile this socket.

```
/path/to/pf1007-ui
# stderr: pf1007: dev hook listening on /tmp/pf1007-run-Ab12xy/dev-hook.sock
printf 'query\n' | nc -U /tmp/pf1007-run-Ab12xy/dev-hook.sock
printf 'tap 640 400\n' | nc -U /tmp/pf1007-run-Ab12xy/dev-hook.sock
printf 'text Smith\n' | nc -U /tmp/pf1007-run-Ab12xy/dev-hook.sock
printf 'key POWER short\n' | nc -U /tmp/pf1007-run-Ab12xy/dev-hook.sock
```

`tap X Y` is still a layout point of the current orientation. The frame's landscape display is `LV_DISPLAY_ROTATION_270`, and LVGL rotates the point the pointer callback returns, so a landscape tap stores `pf_lvgl_rot270_pixel` of that point (unrotated framebuffer width 800). Portrait sets LVGL rotation to 0 and stores the 800×1280 layout point as given. The simulator's rotation is 0, so it stores the layout point. This repo does not copy the binary onto the device and does not put it in `tools/frame/install.manifest`.

The flow harness calls the same parser in-process (`pf_dev_hook_exec`) so `make test` does not depend on socket timing. One unit test in `pf1007-test` speaks the socket.

A flow the product does not implement is listed in `tests/flows/known-failing.txt`. The rule, the summary line, and the growth check are in `docs/flows/README.md`.

## Shipped and dev builds

Item 8, decision N: no USB root console in the shipped image. A USB serial root shell exists only in dev and test images. This repo does not compile that shell in or out. Frame owns the image difference.

| feature | shipped `pf1007-ui` | how it is excluded |
|---|---|---|
| `--screen`, `--list-screens` | compiled in (`pf_cli_parse` is in `UI_SRCS`) | the unit must not pass `--screen`. There is no `#ifdef` that strips the flag. |
| `PF_TRACE` | compiled in, off unless the variable is exactly `1` | leave it unset |
| `pf_config_debug_fail`, `pf_trace_test_set` | linked, because `config/config.c` and `platform/trace.c` are in the frame link | `platform/fbdev_main.c` never calls them |
| `PF_TIMESET_TEST` | not defined on the frame helper or the UI | host `out/bin/pf1007-timeset` only. `pf1007-timeset-prod` and the frame helper omit it. |
| ready file | written after handoff, once the main loop is servicing | `--screen` and the screenshot binary do not write it. `platform/ready.c` is not in `SCREEN_SRCS`, `SIM_SRCS`, or `ASAN_SRCS`. |
| heartbeat, healthy, watchdog | frame binary, main loop and one thread | `platform/supervise.c` is not in screenshots, sim, or asan. `--screen` heartbeats and does not write healthy. |
| single-instance lock | frame and frame-dev, before the framebuffer, input, and the dev-hook socket | `platform/single.c` is not in screenshots, sim, or asan. `pf_single_test_*` is `PF_TEST` only. |
| `pf1007-screens`, `pf1007-sim`, `pf1007-test`, `pf1007-asan`, `pf1007-flow`, host `out/bin/pf1007-prescale` | not copied by `make frame` | host / dev only. The device prescaler is `out/frame/pf1007-prescale`. |
| dev input hook (`pf_dev_hook_start`, string `pf1007-dev-hook`, socket `dev-hook.sock`, any `pf_dev_` or `PF_DEV_SEED` string) | absent from `out/frame/pf1007-ui` | not in `FRAME_SRCS`. The frame compile has no `-DPF_DEV_HOOK`. `tests/check_dev_hook.sh` checks the source list and, when the binary exists, `nm` and `strings`. `make frame-dev` writes `out/frame-dev/pf1007-ui`, which has the hook. `make frame-hook-check` checks both binaries, including `pf_dev_` and `PF_DEV_SEED` in the shipped binary. |
| USB serial root shell | not in this repo | dev and test images only |

stderr lines are prefixed `pf1007:`. They must go to the journal or the serial console, never to `/dev/fb0`. Logs must not contain a password, a session id, or a share link. A source check logs `pf1007: source result=<name> host=<host>` and nothing else from the link. The fetcher does not log the share link or the password (`docs/NETWORK.md`). Restart logs `pf1007: restart`. Power-off logs `pf1007: power off`. Factory reset logs `pf1007: factory reset`. Rollback logs `pf1007: rollback`. A missed acknowledgement logs `pf1007: reboot failed`, `pf1007: poweroff failed`, `pf1007: factory reset failed`, or `pf1007: rollback failed`. A resumed erase logs `pf1007: reset resume`. None of those lines include a secret.

## Checklist for PF1007 Frame

Same shape as SPEC §17.11. These are the hook items. SPEC §17.11 items 1–5 and 7–8 (panel, pfsplash, `pf.diag`) stay Frame's boot checklist and are not re-specified here.

1. [ ] Install `out/frame/pf1007-ui` at `/usr/bin/pf1007-ui`. Install `out/frame/pf1007-prescale` at `/usr/bin/pf1007-prescale`, mode 0755. Install defaults and OFL texts at the paths in Binaries. Install `pf1007-timeset`, `pf1007-ca.pem`, and `udhcpc.script` at the paths in Clock, CA bundle, and DHCP hook. `/usr/lib/pf1007` is mode 0755 root:root. The helper is mode 4750, owner root, group `pf1007`.
2. [ ] Create the non-root UI uid and group `pf1007`. Members are that uid only. Device nodes as in Users and privileges.
3. [ ] `/data` on the SD ext4. Bind `/config` from `/data/config`. Put `/var/lib/pf1007` on `/data`. Create `/run/pf1007` mode 0700, uid 1007, gid 1007 (the UI user). Frame init creates it. `/etc` stays RAM.
4. [ ] Start `pf1007-ui` as that uid after `/dev/fb0` is up. Do not pass `--screen`. Do not set `PF_TRACE`. Umask 022. The UI calls `prctl(PR_SET_DUMPABLE, 0)` at startup. `SIGTERM` volatile-wipes in-RAM secrets (the share password, the Wi-Fi password, the share link, and the wpa connect buffers), sets a flag, joins the photo worker and the fetcher, removes the ready file and the heartbeat file, then `_exit` 0 within 1 s. The handler does not walk the fetcher thread's stack. That password is wiped when the pass returns.
5. [ ] Supervisor: `Restart=on-failure`, `RestartSec=1`, `StartLimitBurst=3`, `StartLimitIntervalSec=60`, `StartLimitAction=reboot`. Exit 0 is not a failure. Exits 2, 3, 4, 5, and 6 are. Exit 6 is another UI holding `/run/pf1007/ui.lock`, or that lock refused. Apply `tools/frame/pf-standalone.proposed.sh`: it `kill -9`s the kernel flock holder of `/run/pf1007/ui.lock` when `/proc/<pid>/exe` is exactly `/usr/bin/pf1007-ui` (or that path plus ` (deleted)`) and the real uid is 1007, including while a child has been alive at least 60 s with a stale `boot_ms` or at least 120 s with a missing heartbeat. Do not `SIGSTOP` a UI. Ready means `/run/pf1007/pf1007-ui.ready` exists and `pid=` is this process, after the first presented frame once the main loop is servicing, not during B0. Heartbeat is `/run/pf1007/pf1007-ui.heartbeat` about every 5 s. Healthy is `/run/pf1007/pf1007-ui.healthy` once, after 120 s continuous from ready. The boot-commit script reads healthy. This repo does not clear bootcount and does not write `upgrade_available=0`.
6. [ ] `wpa_supplicant` without `update_config`. Control socket group `pf1007`, path `/run/wpa_supplicant/wlan0`. RAM config generated by `wpa-gen` from `/config/secrets/wifi.conf` when that file exists. Validate every network block: `psk` matches `^[0-9a-f]{64}$`, `ssid_hex` matches `^([0-9a-f]{2}){1,32}$`, and `key_mgmt` is exactly `NONE` or exactly `WPA-PSK`. Skip a block that fails (`wpa-gen skip block <n> <reason>`, then continue). Emit only those hex fields, plus `priority=2` on the one `chosen=1` block and `priority=1` on every other block. A passphrase is rejected and is never copied. Watch `/run/pf1007/wpa-reapply` (mtime poll). The only apply is `backend/wpa_ctrl.c` writing `wifi.conf`, then touching that path. The UI never calls `add_network`, `select_network`, or `reconfigure`. `wpa-gen` is PF1007 Frame init; the reviewed copy is `tools/frame/wpa-gen.sh`. `make frame` does not install it. Frame's SD install set (that file plus the stage2 proposal) is in `tools/frame/WPA-GEN.md`.
7. [ ] Root `wpa_cli -a` runs the udhcpc command in DHCP hook on connect, and releases on disconnect. No UI verb for DHCP.
8. [ ] `pf1007-timeset` from the initrd, installed 4750 root:pf1007. The helper keeps only `CAP_SYS_TIME`, sets `no_new_privs`, and closes inherited fds at startup. UI without `CAP_SYS_TIME`. A root SNTP fallback keeps the Clock policy. `getrandom` must not block. Prove it with `/usr/lib/pf1007/pf1007-timeset --selftest` (`CapEff: 0000000002000000`, `CapBnd: 0000000002000000`, `NoNewPrivs: 1`) or `grep Cap /proc/<pid>/status` while the helper runs.
9. [ ] No USB root console on the shipped image. Dev and test images only.
10. [ ] No listening socket in `pf1007-ui`. Watch `/run/pf1007/priv-request` and write `/run/pf1007/priv-ack` (Privileged requests). Verbs are `reboot`, `poweroff`, and `rollback`. Perform `rollback` by setting the other boot slot, then reboot. Perform `poweroff` by stopping the fetcher, unmounting, and turning the PMIC off. `reboot` does not erase. Factory reset is the UI's own files, then `reboot`. Do not expect the UI to call reboot, setuid, or to write the U-Boot environment. Create `/run/pf1007` mode 0700, uid 1007, gid 1007, before the UI starts. Frame init creates it. Write `ui/other_slot` when the other slot is bootable.

## Early device build

F1–F12, with Frame's answers of 2026-10-19. Each row is what Frame supplies.

| # | Frame supplies | File / interface | When |
|---|---|---|---|
| F1 | Install layout from `make frame`. | `/usr/bin/pf1007-ui` from `out/frame/pf1007-ui`. `/usr/bin/pf1007-prescale` from `out/frame/pf1007-prescale`, mode 0755. `/usr/share/pf1007/defaults/`. `/usr/share/doc/pf1007/fonts/`. `/usr/lib/pf1007` mode 0755 root:root. `/usr/lib/pf1007/pf1007-timeset` mode 4750 root:pf1007 (the manifest lists 4750 root pf1007; `make frame` stages the build file 0750 because a non-root build cannot set setuid; `tools/frame/install-timeset.sh` installs mode 4750 root:pf1007 and creates `/var/lib/pf1007` mode 0750 root:pf1007). `/usr/share/pf1007/pf1007-ca.pem`. `/usr/share/pf1007/udhcpc.script` mode 0755. | Image build |
| F2 | Non-root uid in group `pf1007`. That uid owns `/config`, `/config/secrets` (0700), `/data/photos`, and `/run/pf1007` (0700, uid 1007, gid 1007, created by Frame init). `/var/lib/pf1007` is on `/data`, owned by uid 0, mode `0750` root:pf1007. The helper refuses group or other write, including mode `01770`. Device nodes in Users and privileges. uid 0: the fetcher and the clock runner refuse to start. | group `pf1007`; `/dev/fb0`; input event nodes named `silead_ts` and `axp20x-pek`; backlight sysfs; light sensor sysfs read-only (in_voltage0_raw); wpa socket group | Image build |
| F3 | Persistent store is the SD card's ext4 `/data`. `/config` is a bind from `/data/config`. `/var/lib/pf1007` is a bind onto `/data`. A symlink is not followed. `/run/pf1007` is RAM, created by Frame init, uid 1007, gid 1007, mode 0700. `/etc` is RAM. If `/var/lib/pf1007` is not persistent, `clock.floor` resets to the build instant (safe, weaker). | `/data`, `/data/config`, `/data` path for `/var/lib/pf1007` | Before first UI start |
| F4 | `pf1007-timeset` ships in the initrd. Install it mode 4750, owner root, group `pf1007`. The helper keeps only `CAP_SYS_TIME`, sets `no_new_privs`, and closes inherited fds at startup. The UI must not hold `CAP_SYS_TIME`. A replacement root SNTP helper must keep the Clock policy. | `/usr/lib/pf1007/pf1007-timeset` | Image build |
| F5 | `wpa_supplicant` on `wlan0`, no `update_config`. `ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007`. The client opens `/run/wpa_supplicant/wlan0`. `wpa-gen` builds the RAM config from `/config/secrets/wifi.conf`. Validate every block (`psk` `^[0-9a-f]{64}$`, `ssid_hex` `^([0-9a-f]{2}){1,32}$`, `key_mgmt` exactly `NONE` or `WPA-PSK`). Skip a failing block (`wpa-gen skip block <n> <reason>`). Emit only those hex fields, plus `priority=2` on the one `chosen=1` block and `priority=1` on every other block. A passphrase is rejected and is never copied. The single apply path: the UI writes that file (with `chosen=1` on the joined block), then touches `/run/pf1007/wpa-reapply`. It never calls `add_network`, `select_network`, or `reconfigure`. A root watcher polls the touch mtime and reconfigures. Every saved network stays enabled. The writer of `wifi.conf` is `backend/wpa_ctrl.c`. The UI retries if the socket is absent. `wpa-gen` is PF1007 Frame init; copy in `tools/frame/wpa-gen.sh`. | `/run/wpa_supplicant/wlan0`, `/config/secrets/wifi.conf`, `/run/pf1007/wpa-reapply`, client dir `/run/pf1007/wpa` | wpa before the UI; the creds file is written when a connect starts and kept after success, or a hand-placed file that already passes the checks |
| F6 | Root `wpa_cli -a` action script. On `CONNECTED` the device script still runs `udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -q -n -t 5` until PF1007 Frame applies `tools/frame/wpa-action.proposed.sh`. That one-shot client exits after one lease. The proposed command is `udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -p /run/pf1007-udhcpc.wlan0.pid -t 5 -b`, which renews. The proposal logs to `/run/pf1007-wpa-action.log` (0600, root-owned; symlink, non-regular, or another owner refused; larger than 64 KB truncated in place). Children run with `env -i`, the fixed PATH, and `LC_ALL=C`. Owner checks use `stat`. It stops a pid only when comm, the pidfile argument, all `Uid:` fields, and `/bin/busybox` (or that path with ` (deleted)`, logged once) match. On renew the hook skips the address flush only when that address is the only IPv4 address. `udhcpc.script` has no environment test hooks; the host test runs a substituted copy. The device script still logs to `/tmp/wpa-action.log` until the proposal is applied. Release on `DISCONNECTED`. DHCP follows the supplicant's `CONNECTED` and `DISCONNECTED` after the watcher reconfigures from `wifi.conf`. The UI does not select a network and does not reconfigure. No privileged UI request for DHCP. | `/usr/share/pf1007/udhcpc.script` | Every association |
| F7 | `/etc` is RAM. Only the udhcpc script writes `/etc/resolv.conf`. The fetcher reads up to 3 nameservers. | `/etc/resolv.conf` | After DHCP |
| F8 | Outbound only: UDP 53, UDP 123, TCP 443. No listening socket in our processes. The wpa client uses two connected datagram endpoints (commands and events). Photo-dir inotify is not a service. | firewall; no inbound | Runtime |
| F9 | Start `/usr/bin/pf1007-ui` as the UI uid after the fb is up. Args may be omitted: config `/config` (`PF_CONFIG_DIR` or `--config-dir`), photos `/data/photos` (`--photo-dir`, else `<config>/photo_dir`, else the default). `SIGTERM` volatile-wipes in-RAM secrets, sets a flag, joins the photo worker and the fetcher, removes the ready file and the heartbeat file, then `_exit` 0 within 1 s. Do not pass `--screen`. Do not `SIGSTOP` the UI. Ready is `/run/pf1007/pf1007-ui.ready` after the first servicing frame past B0. Heartbeat and healthy are the files in Heartbeat and Healthy. The single-instance lock is always `/run/pf1007/ui.lock` and does not follow `PF_RUN_DIR` (see Single instance). Create `/run/pf1007` before the UI, including a dev binary. A missing directory is exit 6 before the framebuffer opens. `PF_RUN_DIR` still selects ready, heartbeat, and the hook socket. Supervisor as in Exit codes, counting exit 6, from `tools/frame/pf-standalone.proposed.sh`. The 2-minute commit reads healthy; bootcount and `upgrade_available=0` stay on that script. The fetcher thread starts with the UI when uid is not 0. | `pf1007-ui`, `/run/pf1007/pf1007-ui.ready`, `/run/pf1007/pf1007-ui.heartbeat`, `/run/pf1007/pf1007-ui.healthy`, `/run/pf1007/ui.lock` | Every boot |
| F10 | `getrandom` must not block. TLS and DNS call it. | kernel CRNG | Before the first fetch |
| F11 | stderr to the journal or serial, never `/dev/fb0`. No passwords, session ids, or share links in the log. | journal | Runtime |
| F12 | USB serial root shell in dev and test images only. None on the shipped image (item 8). The frame and the fake write `/config/secrets/synology.conf` when a share link is added, mode 0600, owner the UI uid. The fetcher thread reads that file. A hand-placed file in the same shape still works. | `/config/secrets/synology.conf` | Dev images; also written by the source UI |

`synology.conf` for that hand placement:

```
share_url=<QuickConnect share URL>
password=<share password or empty>
```

Out of scope for this contract, and not built here: SPEC §19 gaps (including the time-zone and sleep-time pickers), button corner radius, and the separate fetcher process (Follow-up 6). The wpa client, the share-link check, and the status reader are the frame build (`backend/wpa_ctrl.c`, `backend/source_live.c`, `backend/status.c`). Reboot, poweroff, and rollback are the request files in Privileged requests.
