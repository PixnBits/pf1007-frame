# Bound aic8800 RX reassembly length

## Goal

Patch `0014-bound-rx-reassembly-room.patch` checks tailroom before every `skb_put` into the 2000-byte defrag skb in `rwnx_rxdataind_aicwf`. Host tests fail if the series line, the three checks, or the fits predicate is removed.

Wrong if the overflow path frees a listed entry, changes GFP or locking, or edits any other path. The submodule checkout stays untouched.

## Decisions

- Generate the patch from the pin after `0001`–`0013`, DEP-3 header plus `diff -ruN`. It must apply with `-F0` and no offset.
- First fragment: the entry is not listed and has no timer, so free the new skb, the entry, and the incoming skb.
- Middle and last: `u32 pf_n = skb->len - (pull_len - 8)`. On failure set `next_fn` to `PF_DEFRAG_DEAD` (`0xff`) and return. The existing timeout frees the entry. Do not free it inline.
- `pf_defrag_fits` sits between the host-test markers and uses only `u32` and `bool`.
- `PF_AIC8800_REPO` selects the git archive. The default stays the submodule. Two mutations run `tests/check_aic8800_patches.sh` on a work copy that has no `.git`.

## Tests

- `sh tests/check_aic8800_patches.sh` prints `aic8800 defrag room ok` then `aic8800 patches ok`.
- A scratch series without the `0014` line fails.
- `sh tests/check_image_gates.sh` stays all PASS.
- `sh tools/check_image_gate_mutations.sh` catches the previous 13 plus `aic8800-defrag-series` and `aic8800-defrag-fits`.
- `sh tests/check_wifi_modules.sh` and `git diff --check`.

## Out

No device access, no Docker, no `make image-*` / `make wifi-modules` / `make test`, no push, no submodule edit.
