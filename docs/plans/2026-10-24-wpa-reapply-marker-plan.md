# wpa reapply marker names the requested network

## Goal

`/run/pf1007/wpa-reapply` names the network this attempt asked for, so the watcher skips reconfigure only when that network is the one already associated.

## Wrong if

- The file contains a PSK, a passphrase, or the text `psk`.
- Revert or forget leaves a marker. A forget of the connected network would then be skipped.
- A symlink is followed, or a non-regular file is treated as the trigger.
- An SSID longer than 32 bytes is written.
- Any file outside `backend/wpa_ctrl.c`, the wpa tests, the test-binary env entry, and `tools/frame/tests/reapply/run.sh` is edited.

## Decisions

- `touch_reapply(w, ssid)` opens with `O_CREAT|O_WRONLY|O_TRUNC|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK` and mode 0644, keeps the `fstat` `S_ISREG` check and `futimens`, and closes on every path.
- When `ssid` is non-NULL, non-empty, and `strnlen` is 1..32, the file is exactly `ssid_hex=` plus lowercase hex of those bytes plus a newline. NULL, empty, or longer writes no line (the truncate leaves the file empty).
- The line is built in a local buffer. Short writes and `EINTR` retry. `EAGAIN` fails. The buffer is wiped. The PSK is not read.
- Join passes `w->conn_ssid`. Revert and forget pass NULL.
- C tests use the public join, cancel, and forget calls. The shell test runs that same binary with `PF_REAPPLY_MARKER_DIR` so `read_req` and the skip branch see bytes the C code wrote. No new Makefile target.

## Tests

- After join: ASCII, a name with spaces and quotes, bytes 0x01 and 0xff, a 32-byte SSID. A longer pre-existing file is truncated. A symlink is refused, its target unchanged, and the call reports not touched. The file has no passphrase, no PSK hex, and no `psk`. Revert and forget leave it empty, including forget while connected.
- `run.sh`: the C binary writes the marker under the script's temp dir. `read_req` returns that hex. When LIVE matches, the skip branch runs.

Lesson: `~/.grok/lessons/pf1007-frame-reapply/reapply-marker-ssid.md`.

## Files

- `backend/wpa_ctrl.c`
- `tests/test_wpa.c`
- `tests/test_main.c` (env entry only)
- `tools/frame/tests/reapply/run.sh`
