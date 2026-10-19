# Hooks

Frame-side setup for the binaries this tree builds. Nothing here opens a device.

## Clock

`pf1007-timeset` is the only program that calls `clock_settime`. It reads one decimal unix time, applies the saved floor, the 300-second backward slack, and the upper bound (build instant plus 20 years), then sets the clock. A test build may also pass the floor-file path. The helper does nothing else.

Installing the capability is Frame-side. Grant `cap_sys_time=ep` to `/usr/lib/pf1007/pf1007-timeset` only:

```sh
setcap cap_sys_time=ep /usr/lib/pf1007/pf1007-timeset
```

`pf1007-ui` does not hold `CAP_SYS_TIME`. The fetcher does not hold it either. `make frame` writes the helper to `out/frame/lib/pf1007/pf1007-timeset`.

The last accepted time is `/var/lib/pf1007/clock.floor`. The file is replaced atomically and only moves forward. A missing file uses the build instant (`PF_SOURCE_DATE_EPOCH`).

## CA bundle

The fetcher reads `/usr/share/pf1007/pf1007-ca.pem` and no other path. The sha256 from `third_party/LOCK` is compiled into the binary and checked before the file is parsed. `make frame` installs that one copy under `out/frame/share/pf1007/`. It does not install an `/etc` copy, and the config file has no `ca_path` key.

## Storage

A new download needs 8 MiB free under both a 200 MiB reserve (`statvfs` available bytes) and a 1 GiB photo-store quota. The status string is `storage_full` (SPEC 07z). Already stored renditions are left in place. The 07z screen is not wired in this tree.

## Follow-up 6 — separate fetcher process

`platform/fbdev_main.c` still starts the fetcher as one thread inside `pf1007-ui` and joins it on `SIGTERM` or `SIGINT`. Screenshots and the simulator use `backend/backend_fake.c` and do not start that thread.

Splitting it is a later change, not this round. `pf1007-fetch` would be its own uid, with no `CAP_SYS_TIME`. `pf1007-timeset` stays a third binary and is the only `clock_settime` caller. The fetcher would read the mode-0600 secrets file (the owner must be that uid) and write only `synology.state` and the photo directory. The UI would only read the status file and the photo directory. There is no other IPC in that design.
