# PR 42 soft follow-ups (device watcher)

## Decisions

- Marker comment and docs describe the bytes the watcher already accepts: `ssid_hex=<hex>`, or those bytes plus one newline. Any byte after the first newline is not a marker.
- The missing-`timeout` line stays appended to `$W`. The existing test keeps that assertion.
- `priv-request` and `wifi.conf` (`wc_empty`) are read as the UI user: `timeout 2`, `su -s /bin/sh "$WANT_USER"`, a fixed `-c` literal, pipefail, then type, owner, and size checks. A failed check does not act. A file larger than the cap is rejected, not truncated and accepted.
- `su`'s user argument is `"$WANT_USER"`. That name is not placed inside the `-c` string.
- `wpa-gen` writes `/run/wpa/wpa.conf.new` (directory is root, mode 0700). The watcher moves that file onto `$C` only on the accept or reconfigure branches, and deletes it on every live-kept branch. `network=` is counted on the staging file.

## Files

- `tools/frame/pf-standalone.proposed.sh`
- `tools/frame/tests/reapply/run.sh`, `base-watcher.behaviours`
- `tools/frame/tests/reboot-f/run.sh`
- `tools/frame/tests/wpa-gen/hooks-run.sh` (the proposed invocation string only)
- `tools/frame/WPA-GEN.md`, `docs/HOOKS.md` (behavior sentences and the new sha256)

## Tests

- Bytes after the first newline return no marker.
- Missing timeout is still one line in `$W`.
- Priv: wrong owner, size over 256, `su` failure, and a direct `head` do not reboot. A good request reboots only through `su` as `"$WANT_USER"`.
- Marker `su` argv uses the `WANT_USER` value, not a hardcoded name.
- `wc_empty` does not call `head` as root, and a foreign-owned `v=1` file is not an empty config.
- On proposed rc=1, rc=2, rc=3 with no network, and invalid `wifi.conf`, `$C` matches the bytes from before the run.

## Out of scope

Pinned `pf-standalone-reapply.sh`, `frame-current` copies, `wpa-gen.sh`, `mkrd-blind.sh`, mainline init, and anything outside this worktree.
