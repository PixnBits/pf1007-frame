# flows-frame

On-frame runner for `docs/flows/FLOWS.md`. `run.sh` starts a fresh dev UI on a RAM copy of the frame config, drives each flow through the dev-hook socket, and prints one result line per flow. With the built-in defaults, the text sent to the frame matches the original runner.

`run.sh` sha256 `e00c5baebcb6e12919b4bd3ac635650f5ec12e663800394fef60aee0aebb5751`.

## Safety

Frame config, seeds, and app writes stay in RAM (`/tmp/pfcfg` by default). The known-failing list is read only. Each line sent to the frame must be under 550 characters. `redact` runs on log and echo output. Wi-Fi passwords are typed only through the on-screen keyboard, via the hook command `text`.

The dev hook accepts a client only when the peer uid is the UI uid. Every `hookc` command is `su -s /bin/sh` as `PF_FLOWS_UI_USER` (default `pf1007`). That is the account the dev UI runs as.

`REALAP=1` joins only `PF_FLOWS_LAB_SSID`. The frame stays on that SSID. The runner does not rejoin a household network and does not restore Wi-Fi afterwards. `PF_FLOWS_HOME_SSID`, when set, is only a pre-run guard exception and is refused as a join target. Empty means the guard accepts only the lab SSID.

The PSK line in `PF_FLOWS_REALAP_CONF` is read only when `REALAP=1`. The flow log records `<psk>`. `--print-config` reports that file as present, absent, or unreadable and does not read its contents.

## Config

Highest precedence first:

1. `PF_FLOWS_*` and the legacy names `REPO`, `TAG`, `LOG`, `REALAP`, `RA_DOWN`, `ONLY` already set in the environment
2. Assignments in the config file
3. Built-in defaults

The file is the first of `--config FILE`, `$PF_FLOWS_CONF`, and `${XDG_CONFIG_HOME:-$HOME/.config}/pf1007/flows-frame.conf` when that file exists. It is bash (`VAR=value`) and is sourced. A name that was set in the environment is written back after sourcing. A dependent default (`PF_FLOWS_HELPER_DIR`, `LOG`, and the other paths that follow `PF_FLOWS_PF_DIR`) is computed from the value that won when neither the environment nor the file set that name. An empty `TAG`, `LOG`, `REPO`, or `REALAP` is treated as unset. An empty `PF_FLOWS_HOME_SSID` is meaningful.

`flows-frame.conf.example` lists every variable as a comment, plus an empty `PF_FLOWS_HOME_SSID`. Copy it aside and uncomment the lines you need. Do not put secrets in it.

Frame paths, the interface name, and SSIDs are checked at startup. A value that fails the check exits 2. `PF_FLOWS_SYNO_CONF` is only shown by `--print-config`. Flows do not read it yet.

`pfsh.py` pins `/dev/ttyACM0` and has no device option. The runner exports `PFSH_TTY=$PF_FLOWS_SERIAL` for a variant that honours it. A real run whose serial is not `/dev/ttyACM0` exits 2 when the pfsh file does not contain `PFSH_TTY`. A real run also requires the serial path to be a character device. The runner exports `PF_FLOWS_LAB_CON`, `PF_FLOWS_LAB_SSID`, and `PF_FLOWS_REALAP_CONF` for `realap.sh`. The current `realap.sh` has those three fixed and does not read the exports.

## Quick start

```sh
tools/frame/flows-frame/run.sh --print-config
ONLY=F15 tools/frame/flows-frame/run.sh
```

`--print-config` (alias `--dry-run`) resolves and validates, prints a `NAME=value` table, and exits 0. It does not create the log directory, open the run log, touch the serial device, or install traps. The second command is a real run of one flow.

## REALAP

```sh
REALAP=1 tools/frame/flows-frame/run.sh
```

Wi-Fi join flows use the lab AP instead of the fake-wifi hooks. `REALAP=1` sets `RA_DOWN=1` when `RA_DOWN` is unset, so a pre-step that leaves no ssid passes the guard. `RA_DOWN=0` stays strict. `ok` types the real PSK, `wrong` types `wrong-pass-999`, and `unreachable` takes the AP down before Connect and brings it back up after.

The Wi-Fi guard snapshot carries the SSID as hex of the exact value, with a leading `x` so MAC redaction cannot rewrite it, and lab/home matching is exact. `run.log` and `wifi-guard.log` show the snapshot as `ssid=<lab>`, `ssid=(home)` or `ssid=(other)`. `serial.log` is the raw pfsh transcript (MAC-scrubbed only at exit) and can contain the raw snapshot line, including the hex of the current SSID, and SSID names from UI query output. Treat `serial.log` as sensitive.

## Lab rejoin

When `REALAP=1`, the non-Wi-Fi pre-step (`ra_pre` with no argument) rejoins the lab before each non-Wi-Fi flow. F02 is a Wi-Fi flow, so that pre-step leaves no lab link. After F02 only, the runner calls `ra_pre nonwifi`. If that end rejoin fails, it prints this on stderr and exits 3:

```text
!!! REALAP: F02 end rejoin to $PF_FLOWS_LAB_SSID failed (<status>); stopping
```

The EXIT trap still runs `ra_exit`. `REALAP=0` does not call this rejoin.

The rejoin uses `/tmp/wpa-gen-lab.sh`. That file is a RAM-only test-safety wrapper the frame operator owns. It is not in this repo and it is never on the SD card. The test reapply watcher runs it in place of `wpa-gen`. The wrapper:

1. Runs `/usr/lib/pf1007/wpa-gen.sh` with the same two arguments and keeps that exit status. Frame installs that path from `tools/frame/wpa-gen.sh` together with the stage2 proposal (install set in `tools/frame/WPA-GEN.md`). The wrapper is not that file and is not on the SD card.
2. Adds `disabled=1` to every network block whose SSID is not the lab SSID (quoted or hex form), writing a mode-0600 temp file and moving it over the output.
3. Only when `/tmp/lab-append` and `/tmp/lab.net` both exist (set for non-Wi-Fi flows only) and there is no lab block, appends the lab block.
4. Logs `non-lab disabled (N of M)` and exits with wpa-gen's status.

A test reconfigure can never associate to a non-lab network.

## Variables

| Name | Default |
|---|---|
| `PF_FLOWS_PF_DIR` | `$HOME/pf1007` |
| `PF_FLOWS_HELPER_DIR` | `$PF_FLOWS_PF_DIR/tests/flows-frame` |
| `PF_FLOWS_PFSH` | `$PF_FLOWS_PF_DIR/bin/pfsh.py` |
| `PF_FLOWS_FBSPLIT` | `$PF_FLOWS_PF_DIR/pftest/fbsplit.py` |
| `PF_FLOWS_SERIAL` | `/dev/ttyACM0` |
| `PF_FLOWS_LOG_ROOT` | `$PF_FLOWS_PF_DIR/logs` |
| `TAG` | `8052285` |
| `LOG` | `$PF_FLOWS_LOG_ROOT/flows-$TAG` |
| `REPO` | `/tmp/pf-test` |
| `REALAP` | `0` |
| `RA_DOWN` | unset (`1` when `REALAP=1` and this is unset) |
| `ONLY` | unset (every flow) |
| `PF_FLOWS_LAB_SSID` | `pf1007-lab` |
| `PF_FLOWS_LAB_CON` | `pf1007-lab-ap` |
| `PF_FLOWS_REALAP_SH` | `$PF_FLOWS_HELPER_DIR/realap.sh` |
| `PF_FLOWS_REALAP_CONF` | `$PF_FLOWS_PF_DIR/secrets/realap.conf` |
| `PF_FLOWS_HOME_SSID` | empty |
| `PF_FLOWS_SYNO_CONF` | `$PF_FLOWS_PF_DIR/secrets/hil-synology.conf` |
| `PF_FLOWS_FR_RUN` | `/tmp/pf1007-run` |
| `PF_FLOWS_FR_HOOKC` | `/tmp/hookc` |
| `PF_FLOWS_FR_UI` | `/tmp/pf1007-ui-dev` |
| `PF_FLOWS_FR_CFG` | `/tmp/pfcfg` |
| `PF_FLOWS_FR_DEVLOG` | `/tmp/pfdev.log` |
| `PF_FLOWS_FR_WPA_CTRL` | `/run/wpa_supplicant` |
| `PF_FLOWS_FR_IFACE` | `wlan0` |
| `PF_FLOWS_FR_CONFIG` | `/config` |
| `PF_FLOWS_FR_PHOTOS` | `/data/photos` |
| `PF_FLOWS_FR_WPAGEN` | `/tmp/wpa-gen-lab.sh` |
| `PF_FLOWS_UI_USER` | `pf1007` |

`--help` prints the same list. Frame paths must match `^/[A-Za-z0-9._/-]+$`, the interface `^[A-Za-z0-9._-]+$`, and an SSID `^[A-Za-z0-9 _.-]{1,32}$` with no leading or trailing space.

## Output and exit codes

A real run writes `$LOG/run.log`, `$LOG/serial.log`, `$LOG/wifi-guard.log`, and `$LOG/fbshots/`. Each flow prints `PASS`, `FAIL`, `PENDING`, `KNOWN-FAILING`, or `UNEXPECTED-PASS`, then a summary and `VERDICT: PASS` or `VERDICT: FAIL`.

| Exit | Meaning |
|---|---|
| 0 | `--help`, `--print-config`, `--dry-run`, or `VERDICT: PASS` |
| 1 | `VERDICT: FAIL` |
| 2 | usage, unreadable config, bad frame path or SSID, serial is not a character device, or pfsh has no `PFSH_TTY` |
| 3 | Wi-Fi guard stop, `REALAP=1` with no PSK, or F02 end rejoin failure |
