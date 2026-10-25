# wpa-gen (device-side, copied from PF1007 Frame for CISO review)

Copied byte for byte; do not edit here. `make test` runs `tools/frame/tests/wpa-gen/hooks-run.sh`, which runs Frame's own `run.sh` unchanged from a scratch copy, then the docs/HOOKS.md cases in `hooks-cases/` + `hooks-expect.txt` and the extra CISO cases (FIFO, exit 2, uid lookup).

| repo file (tools/frame/) | source (~/pf1007/) | sha256 |
|---|---|---|
| wpa-gen.sh | sdboot/stage2/wpa-gen.sh | `64d9e0eee4bb781ce6380ef7ffef3c15d2a4a6085d560a5442893989d7f9a1a1` |
| tests/wpa-gen/run.sh | tests/wpa-gen/run-proposed.sh | `c1214145e59fab24b9becd92d5de8f8f4558a8dedc3068987a31c52b95360ee4` |
| tests/wpa-gen/check.sh | tests/wpa-gen/check.sh | `010d5b57cc2184f3ed75d3c922a137461ba9f1063f148b6167bbb7b7b42d2da2` |
| tests/wpa-gen/fixtures/01-valid | tests/wpa-gen/fixtures/01-valid | `a830e77bdfbe5bffa56d08b976056297aca068d8f79560a60ee79f5ee6cf698f` |
| tests/wpa-gen/fixtures/02-quoted-psk | tests/wpa-gen/fixtures/02-quoted-psk | `b51105cfba72868778b0c2acc71a80d4655276866f5725c6291f820c1653bd44` |
| tests/wpa-gen/fixtures/03-injected-brace | tests/wpa-gen/fixtures/03-injected-brace | `fbb77b4f7cfff3145603e875100a40252d2917545604e1a113e849d9ac8d3253` |
| tests/wpa-gen/fixtures/04-extra-key | tests/wpa-gen/fixtures/04-extra-key | `6686f6b97eb355e6999204ba5cba005052300f3fca4d724d38e8d63c991c6768` |
| tests/wpa-gen/fixtures/05-uppercase-hex | tests/wpa-gen/fixtures/05-uppercase-hex | `fc1ec9a2f302d933170a71326ed4df1b97c993954a8bfb4bd267a770ebc1ac4e` |
| tests/wpa-gen/fixtures/06-psk-31 | tests/wpa-gen/fixtures/06-psk-31 | `5d90f9fa9116ed11b5a75afcd55b5126fc208013f3f16ef86969ce46761a7845` |
| tests/wpa-gen/fixtures/07-empty | tests/wpa-gen/fixtures/07-empty | `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855` |
| tests/wpa-gen/fixtures/08-duplicate-key | tests/wpa-gen/fixtures/08-duplicate-key | `22d6f2adca1eccf5c806fc877ce40acbe51fff68c6bdd754d33c98b8341b4e60` |
| tests/wpa-gen/fixtures/09-control-char | tests/wpa-gen/fixtures/09-control-char | `7547ac77799e5d05cd8eb89867d357178c9a10a3b8a935a5f7c72d3ec87c9113` |
| tests/wpa-gen/fixtures/10-bad-keymgmt | tests/wpa-gen/fixtures/10-bad-keymgmt | `075ba2882bc2121c2e608bdcc039244ce4d15947925ae0031cc32af900f3ba76` |
| tests/wpa-gen/fixtures/13-oversize | tests/wpa-gen/fixtures/13-oversize | `1166f17204bba138a02aa6a2e89d07fe65b38ed8c9b7d1c087699a5b2d6c0c1c` |
| pf-standalone-reapply.sh (lines 5-28 = source lines 51-74: wst fallback + watcher) | sdboot/stage2/pf-standalone.sh @ `00cde2f84fd56d0563869f6a0cd38c209f921a139c7cb04aaeee4427780ff4bc` | section `990c350c17f6676676998465b7b123511ef11cb40563b1871df861e73d441390` (copy lines 5-28: `990c350c17f6676676998465b7b123511ef11cb40563b1871df861e73d441390`) |

## Proposed reapply watcher

`pf-standalone-reapply.proposed.sh` is the current reapply watcher from PF1007 Frame `sdboot/stage2/pf-standalone.sh` (lines 77-95, source sha256 `34a5d85b53d6b89c5cac6b13bf831fc7f86b1269c0f964d1dea2f3eb8329b5ae`) with two behavior changes. An explicit reapply runs `wpa_cli reconfigure` even when `wpa-gen` rewrites the same bytes. The live supplicant network list can drift (a network removed or disabled at runtime). Leaving that list stale means Connect has nothing to associate to, and the UI times out. Reconfigure is also not skipped just because the associated SSID appears in the generated file.

Skip only when the network the UI requested is the one already associated. `wifi.conf` has no requested-SSID field: blocks stay in file order with no priority, and `touch_reapply` only bumps the mtime of an empty `wpa-reapply`. The optional marker is that file's first line, read at most 128 bytes, exactly `ssid_hex=` plus lowercase hex for 1–32 bytes. The live value is `wpa_cli get_network <id> ssid` while `wpa_state=COMPLETED` (a quoted value is the bytes between one leading and one trailing quote, hex-encoded as-is; bare hex is lowercased). The skip is exact string equality of those two hex values. No marker, a malformed marker, or a different network reconfigures. The UI does not write the marker yet; it already avoids applying the joined SSID (`backend/wifi_wpa.c` -> `pf_wpa_already`), so the skip is defence-in-depth until it does. The marker is untrusted (the UI writes it, root reads it): it is never evaluated and never used as a pattern.

Two guards stay unchanged. `wpa-gen` exit 2 keeps the previous file and does not reconfigure. A result with no usable `network=` block keeps the live config.

PF1007 Frame must apply the same change to `sdboot/stage2/pf-standalone.sh`. This repo cannot change the device script. The pinned extract `pf-standalone-reapply.sh` is the older watcher and stays byte-pinned in the table above. `make test` runs `tools/frame/tests/reapply/run.sh`.

## Proposed wpa_cli action script

`wpa-action.proposed.sh` is a proposed replacement for PF1007 Frame `sdboot/stage2/wpa-action.sh` (sha256 `150538d64e67cb1b61ccadefef01fdafff7012b1ef39f0e71549a791a40ee705`). The byte copy is `tests/wpa-action/frame-current.sh`. The device script runs `udhcpc` with `-q` and `-n`, so it takes one lease and exits. The address then stays on the interface past the lease (3600 s) and is never renewed.

The proposal logs to `/run/pf1007-wpa-action.log`. The file is created mode 0600 and must be owned by root. A symlink, any other non-regular file, or a different owner is refused. Refused logging goes to `/dev/null`. A regular root-owned log larger than 64 KB is truncated in place; the next line is `log truncated`. udhcpc and deconfig run with a clean environment (`env -i`, the fixed `PATH`, and `LC_ALL=C`) and their output goes to that same target. `PATH` is fixed to `/sbin:/usr/sbin:/bin:/usr/bin`. Owner checks use `stat`. There is no environment test mode. The host test runs a copy with those lines substituted.

On `DISCONNECTED` it still runs `udhcpc.script deconfig`. On `CONNECTED` it starts one long-running client:

```sh
udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -p /run/pf1007-udhcpc.wlan0.pid -t 5 -b
```

BusyBox 1.35 blocks until the first lease or five discovers, then daemonizes and keeps renewing, or retries when no lease arrives. A later `CONNECTED` or `DISCONNECTED` stops that pid only when `/proc/<pid>/comm` is `udhcpc`, the pidfile path is one argument, all four `Uid:` fields are 0, and `/proc/<pid>/exe` is `/bin/busybox` or that path with ` (deleted)`. A deleted exe is logged once. The pidfile must be owned by root. Its path is `/run/pf1007-udhcpc.<ifname>.pid`.

The current device script still logs to `/tmp/wpa-action.log` until PF1007 Frame applies this proposal. PF1007 Frame must apply this to `sdboot/stage2/wpa-action.sh`. This repo cannot change the device script. `make test` runs `tools/frame/tests/wpa-action/run.sh` (no root, no network). The byte copy is left unchanged.

`udhcpc.script` has no environment test hooks. The host test runs a substituted copy. On `renew` it skips the address flush and the add only when `addr show` succeeds and the matching address is the only IPv4 address. Two or more IPv4 addresses, a different address, a different prefix, no address, or a failed `addr show` still flushes and adds. `bound` always flushes and adds.
