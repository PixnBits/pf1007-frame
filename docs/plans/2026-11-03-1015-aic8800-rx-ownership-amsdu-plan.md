# AIC8800 RX reassembly ownership and A-MSDU bounds

## Goal

Patch `0015-rx-defrag-ownership-and-amsdu-bounds.patch` gives each reassembly entry one owner, rejects an A-MSDU subframe that does not fit, and uses `GFP_ATOMIC` for the allocations taken under `defrag_lock`. Host tests fail if that ownership, the subframe checks, or those allocation flags are removed.

Wrong if `0014` changes, the overflow path frees a listed entry, the patch needs fuzz or an offset, or the submodule checkout is edited.

## Decisions

- Generate the patch from the pin after `0001`–`0014`, DEP-3 header plus `diff -ruN`. It applies with `-F0` and no offset.
- Whoever unlinks an entry from `defrag_list` under `defrag_lock` owns it and is the only side that frees it. The timeout callback returns when the entry is already unlinked, and it drops the lock before it frees. The completion path unlinks under the lock, drops the lock, then `del_timer_sync` outside the lock.
- A listed entry has its timer set up and armed before `list_add_tail`.
- Middle and last fragments share one append helper. On a length that does not fit, `next_fn` becomes `PF_DEFRAG_DEAD` and the entry stays listed for the timeout. The first-fragment tailroom check from `0014` stays where it is.
- A-MSDU: reject `sublen` below 8 or past the remaining bytes before any copy, stop when `skb_pull` cannot advance, cap the subframe count, and free the subframe skb when there is no vif.
- `kzalloc` and the 2000-byte `__dev_alloc_skb` under `defrag_lock` use `GFP_ATOMIC`. The dead `#else` allocation uses `GFP_ATOMIC` as well.
- The host harness compiles the marked regions of the patched `rwnx_rx.c`. `PF_AIC8800_REPO` still selects the git archive.

## Tests

- `sh tests/check_aic8800_patches.sh` prints `aic8800 defrag room ok`, `aic8800 defrag harness ok`, then `aic8800 patches ok`.
- A scratch series without the `0015` line fails.
- `sh tests/check_image_gates.sh` stays all PASS.
- `sh tools/check_image_gate_mutations.sh` catches the previous 15 plus the seven `0015` mutations.
- `sh tests/check_wifi_modules.sh` and `git diff --check`.

## Out

Teardown walk of the reassembly list, and fragment cache keying. No device access, no Docker, no `make image-*` / `make wifi-modules` / `make test`, no push, no submodule edit.
