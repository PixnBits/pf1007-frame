# OTA signing hardening

Approved scope for the update signature work. Implement this and nothing past it.

## In

- P-256 only, on every key in a pinned set and in a key-set object.
- Pinned file holds one or two PEM public keys. More than two, zero, or a placeholder anywhere refuses the set.
- A manifest signature matches if either key of the effective set verifies it. Strict DER, low-S.
- Key-set objects are `update-keyset.txt` plus `update-keyset.sig`. Only the current backup key may sign one. Numbers are monotonic. One-key sets cannot rotate.
- Effective set is the persisted set when all three floor files exist and fully verify. If any of those files exists and the set does not verify, refuse updates (`NOKEY`). Only when none exist does the pinned image set (number 0) apply. A tampered persisted file is left in place.
- Manifest lines `issued_at` (required) and `keyset` (optional). Signed bytes are `PF1007-UPDATE-V2`, the target slot, then the manifest. Key-set bytes are `PF1007-KEYSET-V1` plus the object. No slot on a key-set.
- `issued_at` is monotonic against `update.issued_at`. Equal is allowed. The device clock is not read. The value moves only on a healthy commit, via `pending_issued_at`.
- Build jump cap is 10000 above max(running, floor). 4294967295 stays a parse error.
- `sign.sh` writes both slot signatures, self-verifies them, and can sign a key-set object with a backup key. `issued_at` comes from the flag or `SOURCE_DATE_EPOCH`, never the clock.

## Out

PKCS#11, the key ceremony, draft-release automation, tag protection, and keyset-only updates.

## Deviation

The floor directory also stores `keyset.signer`, the public backup key that signed the persisted object, so a later set can be checked again after reboot. A bad signature or a partial set refuses updates and does not write a lower number.
