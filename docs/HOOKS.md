# Hooks

Frame-side setup for the binaries this tree builds. Nothing here opens a device.

## Clock

`pf1007-timeset` is the only program that calls `clock_settime`. The UI and the fetcher do not. Two verbs:

- A step is one decimal unix time. The helper checks the saved floor, the 300-second backward slack, and the upper bound (build instant plus 20 years) before it changes the clock. A step does not write the floor file. An NTP result is only a pending time in the fetcher process. Nothing is written for it. Pending state is process memory only, and a restart drops it.
- `floor <unix time>` raises `/var/lib/pf1007/clock.floor` and does not call `clock_settime`. The value is a certificate notBefore. The helper never lowers the file. A value below the stored floor leaves the file unchanged and returns 6. The helper refuses a value above the current clock and a value outside the build instant and the upper bound (those return 1). A value equal to the stored floor is rewritten and returns 5.

A step is confirmed only by a verified handshake (certificate verify flags are 0) whose latest notBefore, across the leaf and the intermediates in the verified chain, is at or before the current clock and inside the build instant and the build instant plus 20 years. That notBefore is taken from the chain the verify callback walked. A certificate the server sent that is not in that chain does not move the floor. That handshake clears the pending step and then passes that notBefore to `floor`. The floor file is not written while the step is still pending. The clock and the NTP sample are not the floor value. A notBefore after the current clock, or outside those bounds, is not used: the pending step stays, and the floor file is not written. A failed verify does not clear the pending step and does not write the floor. The trust anchor is not part of that notBefore. The floor only rises: the helper keeps the later of the stored floor and the notBefore.

The frame helper reads only `/var/lib/pf1007/clock.floor`. Its arguments are a step `<unix time>` or `floor <unix time>`. An extra argument, including a path, returns 2. A test build defines `PF_TIMESET_TEST` and may pass the floor-file path. `make frame` does not define that.

The fetcher asks for that update only after a TLS handshake to `global.quickconnect.to` or the relay returns with verify flags clear (`pf_tls_handshake`). The helper cannot see the certificate check. Any process in group `pf1007` that can execute the helper can request a raise. That group is the trust boundary: it should contain only the uid that runs `pf1007-ui` (the fetcher thread today; follow-up 6 is a later process split).

Exit codes:

| code | meaning |
|---:|---|
| 0 | clock stepped |
| 1 | refused by policy |
| 2 | usage |
| 3 | `clock_settime` denied |
| 4 | floor write failed |
| 5 | floor written |
| 6 | floor unchanged (value was below the stored floor; the file was not written) |

A step reports 0, 1, 2, or 3. It does not report a floor result, and a failed floor file is not how a step fails. The floor verb reports 1, 2, 4, 5, or 6.

`pf1007-ui` is required to run as a non-root uid in group `pf1007`. `CAP_SYS_TIME` on the helper matters only in that case. A root process already holds every capability, so the capability on the helper does not describe the UI. On the frame build, uid 0 logs `pf1007: ui is uid 0; fetcher not started` and does not start the fetcher. The rest of the UI still runs.

Installing the helper is Frame-side. F1 is `tools/frame/install-timeset.sh`. The script exits 1 when group pf1007 is missing and prints `group pf1007 is missing`. It does not create the group, and it does not continue after that failure. `--check` exits 0 only when the group exists, and exits 1 with the same message when it does not.

```sh
tools/frame/install-timeset.sh out/frame/lib/pf1007/pf1007-timeset
```

F4, and only while `pf1007-ui` is not root:

```sh
setcap cap_sys_time=ep /usr/lib/pf1007/pf1007-timeset
```

`make frame` writes the helper to `out/frame/lib/pf1007/pf1007-timeset` and sets mode 0750. It does not create group `pf1007` and it does not change the helper's group. It copies `tools/frame/install.manifest` to `out/frame/share/pf1007/install.manifest`:

```
/usr/lib/pf1007 0755 root root
/usr/lib/pf1007/pf1007-timeset 0750 root pf1007
/var/lib/pf1007 0770 root pf1007
```

The helper is not linked into `pf1007-ui`. The sha256 of the current pf1007-ui and pf1007-timeset binaries is not published. Sizes are in `docs/NETWORK.md`. The security follow-up at b4cba3d had a helper of 466620 bytes, sha256 `9a2f6eed7b953aba6bcb9e06a6771d413bc3d2ccca2e3be7ef444ed7cbaf0d89`, and `pf1007-ui` of 7156780 bytes, sha256 `433efb7264683b7f2b9f46b428a23c2500026a7cdf0ff51fd4adcc7b5238f392`.

`/var/lib/pf1007` must persist across reboot. It lives on the eMMC, and Frame confirms that. The floor file is created mode 0600. The directory must already exist and be writable by the `pf1007` group; the helper does not create it. `/run` is RAM and is not used for the floor or for a pending time. If `/var/lib` does not survive a reboot, `clock.floor` is missing and the floor falls back to the build instant (`PF_SOURCE_DATE_EPOCH`). That fallback is safe: it does not keep a future time.

## CA bundle

The fetcher reads `/usr/share/pf1007/pf1007-ca.pem` and no other path. The sha256 from `third_party/LOCK` is compiled into the binary and checked before the file is parsed. `make frame` installs that one copy under `out/frame/share/pf1007/`. It does not install an `/etc` copy, and the config file has no `ca_path` key.

## Storage

A new download needs 8 MiB free under both a 200 MiB reserve (`statvfs` available bytes) and a 1 GiB photo-store quota. The status string is `storage_full` (SPEC 07z). Already stored renditions are left in place. The 07z screen is not wired in this tree.

## Early-build pieces

- `/usr/lib/pf1007`, mode 0755, owner root, group root.
- `/usr/lib/pf1007/pf1007-timeset`, mode 0750, group `pf1007`, with `cap_sys_time=ep` when the UI uid is not root (F1 install, F4 setcap).
- `/var/lib/pf1007`, mode 0770, group `pf1007`, on persistent eMMC. Holds `clock.floor`.
- `/usr/share/pf1007/pf1007-ca.pem`, the pinned bundle.
- `pf1007-ui` started as a non-root uid in group `pf1007`.

## Follow-up 6 — separate fetcher process

`platform/fbdev_main.c` still starts the fetcher as one thread inside `pf1007-ui` and joins it on `SIGTERM` or `SIGINT`. Screenshots and the simulator use `backend/backend_fake.c` and do not start that thread.

Splitting it is a later change, not this round. `pf1007-fetch` would be its own uid, with no `CAP_SYS_TIME`. `pf1007-timeset` stays a third binary and is the only `clock_settime` caller. The fetcher would read the mode-0600 secrets file (the owner must be that uid) and write only `synology.state` and the photo directory. The UI would only read the status file and the photo directory. There is no other IPC in that design.
