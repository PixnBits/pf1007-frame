# Third-party components

The repository is GPL-2.0; see the top-level `LICENSE`. Code under `third_party/` keeps its own licence and notices.

## AIC8800 SDIO driver

| | |
|---|---|
| Upstream | radxa-pkg/aic8800 `55d82dd8c78861cf034a22cc29ebdd21d93b7349` (SDK `aic8800d_linux_sdk_V3.0_2024_0327`, rwnx 6.4.3.0) |
| Fork | `https://github.com/PixnBits/aic8800` at the same commit. The pin is that upstream commit, not a later fork commit. |
| Submodule | `third_party/aic8800` |
| Archive sha256 | `bdc138428ff007d604de81bef86524dcbbb3dabd1a8c0eeda13e8bfc00edafdd` (`aic8800-tar` in `image/sources.lock`, file `$PF_SRC_CACHE/aic8800.tar`) |
| Licence | GPL-2.0. Text: `third_party/LICENSES/aic8800-GPL-2.0.txt` (radxa added this file on the licence branch; it is not in the pinned tree). Both modules use `MODULE_LICENSE("GPL")`. |

The image build copies only `src/SDIO/driver_fw/driver/aic8800/{Kconfig,Makefile,aic8800_bsp,aic8800_fdrv}` and then applies `image/patches/aic8800/series`. It does not copy firmware from the submodule. The fork branch `security-hardening-patches` targets a different upstream tree and is not included. Porting it is a follow-up.

Patches, in order:

1. `0001-sta-only-hardening-and-6.12-compat.patch` — STA-only hardening and Linux 6.12 compatibility.
2. `0002-bounds-checks-in-bt-patch-table-parser.patch` — Bounds-check the BT patch-table parser.
3. `0003-no-bug-on-on-unknown-firmware-freq.patch` — Do not BUG_ON on an unknown firmware channel frequency.
4. `0004-range-check-firmware-supplied-indices.patch` — Range-check firmware-supplied vif, station, and channel indices.
5. `0005-clamp-cfm-copies-and-validate-lengths.patch` — Clamp confirm copies and validate SDIO lengths.
6. `0006-pf-mac-module-parameter.patch` — `pf_mac` parameter. A valid value wins. Empty or invalid uses the efuse address when non-zero, otherwise the upstream default.
7. `0007-advertise-sta-only.patch` — Advertise STA only.
8. `0008-honor-cfg80211-signed-regdb.patch` — Honor cfg80211 and the signed regulatory database.
9. `0009-sta-only-change-station.patch` — STA-only `change_station` for the control port.
10. `0010-rwnx-close-aborts-unanswered-connect.patch` — `rwnx_close` aborts a connect that never got an answer.
11. `0011-reject-wrapped-rx-lengths.patch` — Reject wrapped SDIO receive lengths and short headers.
12. `0012-handle-command-allocation-failure.patch` — Handle command allocation failure on the send path.
13. `0013-random-la-mac-fallback.patch` — When `pf_mac` is unset and the efuse address is blank, use a random locally administered unicast address.
14. `0014-bound-rx-reassembly-room.patch` — Check tailroom before appending an RX fragment to the 2000-byte reassembly buffer. Drop a fragment that does not fit. A later fragment of that reassembly is discarded, and the existing timeout frees the entry. This fixes a reassembly length check found in review.
15. `0015-rx-defrag-ownership-and-amsdu-bounds.patch` — One owner for each RX reassembly entry. The side that unlinks the entry frees it. Bound each A-MSDU subframe before the copy, and use `GFP_ATOMIC` for allocations taken under the reassembly lock. This fixes reassembly ownership and A-MSDU bounds found in review.

Why this pin, and how `0006` differs from the shipped driver source, is in `image/patches/aic8800/README.md`. A rebuild of `36ba1ab` matches the shipped modules' `srcversion`. This series does not: it is `4de599c` plus the `pf_mac` fallback edit, `0013`, the reassembly length check in `0014`, and the reassembly ownership and A-MSDU bounds in `0015`, without the temporary debug logging.

## SHA-256 block function (frame streamstat)

| | |
|---|---|
| Upstream | Linux 6.12.113 `arch/arm/crypto/sha256-armv4.pl` (Andy Polyakov, CRYPTOGAMS, relicensed GPL-2.0) |
| Tarball | `linux` in `image/sources.lock`, sha256 `e09b6727e5c521253f0d41694900b9c38fb7604db7d35238a8197aa9f7de2428` |
| Member sha256 | `f11c3219afa4b775112b56c3511ec19a4159b575120e3703e7a768dc69b1ede1` |
| Vendored | `third_party/sha256-armv4/sha256-armv4.pl` |
| Licence | GPL-2.0. SPDX header and the original OpenSSL/CRYPTOGAMS headers stay in the file |

The frame build generates assembly from that script and links it into `streamstat` only. It is GPL-2.0, the same licence as the top-level `LICENSE`, so the linked `streamstat` is a combined work under GPL-2.0. The initramfs does not ship the script. The portable C hash remains the reference. See `third_party/sha256-armv4/README.md`.

**CISO REVIEW REQUIRED: third-party assembly in an install-gating hash.**
