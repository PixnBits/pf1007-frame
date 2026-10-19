# Hooks

Frame-side setup for the binaries this tree builds. Nothing here opens a device.

## Clock

`pf1007-timeset` is the only program that calls `clock_settime`. The UI and the fetcher do not. Two verbs:

- A step is one decimal unix time. The helper checks the saved floor, the 300-second backward slack, and the upper bound (build instant plus 20 years) before it changes the clock. A step does not write the floor file. An NTP result is only a pending time in the fetcher process. Nothing is written for it, and a restart drops it.
- `floor <unix time>` raises `/var/lib/pf1007/clock.floor` and does not call `clock_settime`. It never lowers the file, never writes a time above the current clock, and never writes a time outside the build instant and the upper bound. A time that is already behind the stored floor is left as it is.

The fetcher asks for a floor raise only after its first full TLS handshake to `global.quickconnect.to` or the relay succeeds. That handshake checks the chain, the hostname, and the certificate dates (`pf_tls_handshake` returns only when the verify flags are clear). The time passed to the helper is the clock at that moment, so the stored floor is at most that verified time. The helper cannot see the certificate check. Any process in group `pf1007` that can execute the helper can request a raise. That group is the trust boundary: it should contain only the uid that runs `pf1007-ui` (the fetcher thread today; follow-up 6 is a later process split).

Exit codes:

| code | meaning |
|---:|---|
| 0 | clock stepped |
| 1 | refused by policy |
| 2 | usage |
| 3 | `clock_settime` denied |
| 4 | floor write failed |
| 5 | floor written |

A step reports 0, 1, 2, or 3. It does not report a floor result, and a failed floor file is not how a step fails. The floor verb reports 1, 2, 4, or 5.

`pf1007-ui` is required to run as a non-root uid in group `pf1007`. `CAP_SYS_TIME` on the helper matters only in that case. A root process already holds every capability, so the capability on the helper does not describe the UI. On the frame build, uid 0 logs `pf1007: ui is uid 0; fetcher not started` and does not start the fetcher. The rest of the UI still runs.

Installing the helper is Frame-side. F1:

```sh
install -d -m 0770 -g pf1007 /var/lib/pf1007
install -m 0750 -g pf1007 /usr/lib/pf1007/pf1007-timeset
```

F4, and only while `pf1007-ui` is not root:

```sh
setcap cap_sys_time=ep /usr/lib/pf1007/pf1007-timeset
```

`make frame` writes the helper to `out/frame/lib/pf1007/pf1007-timeset` and sets mode 0750. The image build does not create group `pf1007`; the device install above does. The helper is not linked into `pf1007-ui`. This tree's helper is 466992 bytes, sha256 `8c9ac915db03c6e0d423120ca08ad269cca8c0f2e9371dd764748610b2102198` (security follow-up at b4cba3d: 466620 bytes, `9a2f6eed7b953aba6bcb9e06a6771d413bc3d2ccca2e3be7ef444ed7cbaf0d89`). `pf1007-ui` is 7157292 bytes, sha256 `7026c0c21a7cc9f0e82edec435ace4f7b8cf8644bc5f01f8c8ed541bff0fad2e` (b4cba3d: 7156780 bytes, `433efb7264683b7f2b9f46b428a23c2500026a7cdf0ff51fd4adcc7b5238f392`). The size table is in `docs/NETWORK.md`.

`/var/lib/pf1007` must persist across reboot. It lives on the eMMC, and Frame confirms that. The floor file is created mode 0600. The directory must already exist and be writable by the `pf1007` group; the helper does not create it. `/run` is RAM and is not used for the floor or for a pending time. If `/var/lib` does not survive a reboot, `clock.floor` is missing and the floor falls back to the build instant (`PF_SOURCE_DATE_EPOCH`). That fallback is safe: it does not keep a future time.

## CA bundle

The fetcher reads `/usr/share/pf1007/pf1007-ca.pem` and no other path. The sha256 from `third_party/LOCK` is compiled into the binary and checked before the file is parsed. `make frame` installs that one copy under `out/frame/share/pf1007/`. It does not install an `/etc` copy, and the config file has no `ca_path` key.

## Storage

A new download needs 8 MiB free under both a 200 MiB reserve (`statvfs` available bytes) and a 1 GiB photo-store quota. The status string is `storage_full` (SPEC 07z). Already stored renditions are left in place. The 07z screen is not wired in this tree.

## Early-build pieces

- `/usr/lib/pf1007/pf1007-timeset`, mode 0750, group `pf1007`, with `cap_sys_time=ep` when the UI uid is not root (F1 install, F4 setcap).
- `/var/lib/pf1007`, mode 0770, group `pf1007`, on persistent eMMC. Holds `clock.floor`.
- `/usr/share/pf1007/pf1007-ca.pem`, the pinned bundle.
- `pf1007-ui` started as a non-root uid in group `pf1007`.

## Follow-up 6 — separate fetcher process

`platform/fbdev_main.c` still starts the fetcher as one thread inside `pf1007-ui` and joins it on `SIGTERM` or `SIGINT`. Screenshots and the simulator use `backend/backend_fake.c` and do not start that thread.

Splitting it is a later change, not this round. `pf1007-fetch` would be its own uid, with no `CAP_SYS_TIME`. `pf1007-timeset` stays a third binary and is the only `clock_settime` caller. The fetcher would read the mode-0600 secrets file (the owner must be that uid) and write only `synology.state` and the photo directory. The UI would only read the status file and the photo directory. There is no other IPC in that design.
