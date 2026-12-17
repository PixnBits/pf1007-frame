# Reinstall identity

## Goal

A reinstall over our own install must accept the same physical eMMC when the stock backup EXT_CSD differs only in fields that normal use changes, and must refuse a different device.

## Wrong if

- A first install on a stock eMMC changes today's accept or refuse result.
- `install.identity`, or a step marker, is enough by itself to pass.
- Missing, short, or unparseable identity data is accepted.
- The reinstall path stores the new live EXT_CSD hash in `install.identity`. Resume compares that hash to the stock backup.

## Decision

Use both candidate checks. Fail closed.

- Byte-for-byte EXT_CSD hash match stays the fresh-stock path, including the all-zero fixture. That path still records `install.identity`.
- Before any user-area step, a hash mismatch is a reinstall only when all of the following hold:
  - `install.identity` is a regular file, its `ext_csd_sha256` equals this backup's hash, and its cid and serial match the live device.
  - Both EXT_CSD blobs parse as exactly 512 bytes. SEC_COUNT matches and is not zero. Every byte that is not on the explicit allowlist matches.
- Otherwise refuse. The log names the failed check (`cid`, `serial`, `capacity`, `ext_csd`, or `identity-file`) and, for register bytes, the differing decimal offsets and field name. It does not log cid, serial, hash, or byte values.
- Do not set the live-ok flag on the reinstall path, so the recorded hash stays the backup hash.
- After a user-area step has started, keep today's marker check. A step marker alone still refuses.

## Tests

1. Backup versus a live EXT_CSD that differs only on allowlisted bytes, with a tied identity file: pass, and the recorded hash is unchanged.
2. Different cid, different serial, different SEC_COUNT: each refuses, logs that check, and logs differing offsets for capacity. The log has no values.
3. Identical live EXT_CSD still takes the fresh path. Existing install tests keep their results.
4. Missing identity file, short EXT_CSD, non-hex EXT_CSD, unparseable cid or serial: refuse.
5. A tied identity file plus one non-allowlisted byte difference: refuse.

Lesson: `~/.grok/lessons/pf1007/reinstall-identity.md`.

## Out of scope

Changing the step-3 resume rule. Running the full two-umask `make test` unless a shared-installer risk shows up in the targeted gate.
