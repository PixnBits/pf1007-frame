# AIC8800 driver patches

The series is applied to a copy of the driver directory in `out/build/aic8800/`.
The submodule checkout is not modified. Each file is a `-p1` patch whose top
is `Kconfig`, `Makefile`, `aic8800_bsp/`, and `aic8800_fdrv/`. `apply_patch`
dry-runs with no fuzz and no offset, then applies.

## Why this base

The pin is `55d82dd8c78861cf034a22cc29ebdd21d93b7349` on
`https://github.com/PixnBits/aic8800`. That commit is upstream
radxa-pkg/aic8800 at the same hash: SDK `aic8800d_linux_sdk_V3.0_2024_0327`
(`rwnx` 6.4.3.0). The driver's 8800DC compatibility tables are
firmware-revision-specific, and this revision matches the stock firmware the
frame already uses.

The fork branch `security-hardening-patches` is a Debian patch series against
a later tree. It was not part of the shipped module build. Porting it is a
follow-up. The build-fix patches named for that later tree are not applied;
Linux 6.12 compatibility is in `0001`.

## Series and the shipped source

The shipped modules were built from the local driver history on top of this
base. This series is those commits from `db0cfa0` through `35b3661`, one file
each, excluding `080ff4c` (temporary debug logging) and `4de599c` (the revert
of that logging). Those two cancel. Applying `0001` through `0012` without the
`pf_mac` fallback edit below reproduces that history at `4de599c` (byte-for-byte
`diff -r`, `.gitignore` files aside).

`0006` is the `pf_mac` change with one deliberate difference from that history.
The local commit installed a fixed fallback address when `pf_mac` was empty or
invalid. No address literal is in this series. A valid `pf_mac` still wins
(`module_param_string(pf_mac, pf_mac, sizeof(pf_mac), 0444)`, the same
`MODULE_PARM_DESC`, and the "pinned MAC always wins" branch). When `pf_mac` is
empty or invalid, the existing efuse path is used if that address is non-zero;
otherwise the driver keeps the upstream default. `get_random_bytes` still runs,
and `pf_pick_mac` overwrites the address only when the parameter parses.

`0013` replaces that blank-efuse default with `eth_random_addr` when `pf_mac`
is unset, so the `aic8800_fdrv` srcversion below is the tree through `0012`;
a set `pf_mac` and a non-zero efuse address still win. The image gate refuses
a path that contains `8800` unless it ends in `.ko`, and any `firmware/*.bin`
path at any depth.

The built modules are therefore the `4de599c` driver plus that fallback
change, `0013`, `0014`, and `0015`. They are not a rebuild of the temporary
debug tree. The srcversion table below is the series through `0013`. `0014`
and `0015` change `aic8800_fdrv`.

The same recipe against `out/build/linux` (vermagic `6.12.113 SMP mod_unload ARMv7 p2v8`) gives these `srcversion` values:

| Tree | `aic8800_bsp` | `aic8800_fdrv` |
|---|---|---|
| `36ba1ab` (debug logging still present) | `67D77D3B7F32D8041ACA678` | `47C169062AA3500065F2952` |
| `4de599c` | `72E34698903AF0C64FC48D7` | `C9F44B391B3A203F093F44F` |
| through `0013` | `72E34698903AF0C64FC48D7` | `FF5C58A092D847A14814F5C` |

The shipped modules match `36ba1ab` on both values. They were built while the temporary debug logging was still in the tree. `aic8800_bsp` from this series matches `4de599c`. `aic8800_fdrv` does not, because of the `pf_mac` fallback edit above.

| Patch | Description |
|---|---|
| `0001-sta-only-hardening-and-6.12-compat.patch` | STA-only hardening and Linux 6.12 compatibility. |
| `0002-bounds-checks-in-bt-patch-table-parser.patch` | Bounds-check the BT patch-table parser. |
| `0003-no-bug-on-on-unknown-firmware-freq.patch` | Do not BUG_ON on an unknown firmware channel frequency. |
| `0004-range-check-firmware-supplied-indices.patch` | Range-check firmware-supplied vif, station, and channel indices. |
| `0005-clamp-cfm-copies-and-validate-lengths.patch` | Clamp confirm copies and validate SDIO lengths. |
| `0006-pf-mac-module-parameter.patch` | `pf_mac` parameter. Valid value wins; otherwise efuse, then the upstream default. |
| `0007-advertise-sta-only.patch` | Advertise STA only. |
| `0008-honor-cfg80211-signed-regdb.patch` | Honor cfg80211 and the signed regulatory database. |
| `0009-sta-only-change-station.patch` | STA-only `change_station` for the control port. |
| `0010-rwnx-close-aborts-unanswered-connect.patch` | `rwnx_close` aborts a connect that never got an answer. |
| `0011-reject-wrapped-rx-lengths.patch` | Reject wrapped SDIO receive lengths and short headers. |
| `0012-handle-command-allocation-failure.patch` | Handle command allocation failure on the send path. |
| `0013-random-la-mac-fallback.patch` | Random locally administered MAC when `pf_mac` is unset and the efuse address is blank. |
| `0014-bound-rx-reassembly-room.patch` | Check tailroom before each copy into the 2000-byte RX reassembly buffer. Drop a fragment that does not fit. |
| `0015-rx-defrag-ownership-and-amsdu-bounds.patch` | One owner for each reassembly entry. Bound A-MSDU subframes. `GFP_ATOMIC` under the reassembly lock. |

`0014` fixes a reassembly length check found in review. The reassembly
buffer is `__dev_alloc_skb(2000)`. Before each `skb_put`, the driver drops
the fragment when the tailroom is smaller than the copy. An over-long first
fragment is freed with the new entry, which is not on the list and has no
timer. An over-long middle or last fragment is dropped and `next_fn` is set
to `0xff`, which is not a fragment number, so later fragments of that
reassembly fail the existing `next_fn` check. The entry and its buffer stay
until the existing timeout (`DEFRAG_MAX_WAIT`) frees them. The patch does
not free that entry on the overflow path.

`0015` gives each reassembly entry one owner. The side that unlinks the
entry under the reassembly lock is the only side that frees it. The
timeout callback returns when the entry is already unlinked and drops
the lock before it frees. The completion path unlinks under the lock,
then waits for the timer outside the lock. The timer is armed before
the entry is listed. A middle or last fragment that does not fit still
leaves the entry listed for that timeout. An A-MSDU subframe length is
checked before the copy, a pull that cannot advance ends the loop, and
the subframe count is capped. The subframe buffer is freed when there
is no vif. Allocations taken under the reassembly lock use `GFP_ATOMIC`.
Follow-ups are a teardown walk of the reassembly list, and fragment
cache keying. This fixes reassembly ownership and A-MSDU bounds found
in review.
