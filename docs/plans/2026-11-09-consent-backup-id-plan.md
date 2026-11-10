# Consent-1 backup id and size

Goal: the backup-complete screen shows the raw eMMC image sha256 and the raw eMMC size on a fresh backup and on a resumed backup. The compressed `.gz` size is secondary. A missing raw hash shows a plain word, never the gzip hash.

Wrong outcome: the screen shows the gzip sha256 or uses the gzip size as the only size; backup, extract, or resume logic changes beyond recording and reading these fields; fonts or icon tables change; `known-failing` or `visual-diff-allow` grows.

## Decisions

- `MANIFEST.txt` keeps today's file lines first (`sha256`, two spaces, size, two spaces, name). After those lines, `pf_write_manifest` adds `raw_sha256=<64 lowercase hex>` and `raw_bytes=<positive decimal>` when the values are valid. `pf_marker_verify_backup` already skips a line with no filename. Extract still matches the gzip basename line only. No parser change.
- Write `raw_sha256` and `raw_bytes` from `PF_PASS1_SHA` and `PF_EMMC_BYTES` only when this process just produced a valid pass-1 hash (stream bytes, because pass 1 replaces the sysfs size). Otherwise keep both values from the existing manifest, then fall back to `PF_EMMC_BYTES` for the byte count only. The manifest-kill partial write uses the same lines so a later rewrite still has them.
- Consent reads only the manifest. It does not read `PF_PASS1_SHA` and it does not read line 1. A missing or invalid `raw_sha256` is the word `unavailable`. A missing `raw_bytes` is the same word, and the gzip size is not passed. The UI still groups the first 12 hex digits. Anything that is not 12 hex characters is shown as given, so `unavailable` stays a word.
- Size text is `15.6 GB (373.2 MB compressed on this card)`: one decimal for both parts, raw size first. The shell passes raw bytes as `--size` and gzip bytes as `--gz-size`. `--size` alone stays a single size. A non-digit `--size` is shown as given and `--gz-size` is ignored, so the gzip size cannot become the main size.
- The text dump uses the same formatter as the drawn screen: `Backup size`, `Backup ID`, then the existing firmware line, privacy paragraph, and Next button.
- Row height follows the wrapped value. The left column may grow and stays on the 1280×800 screen. Labels on the screen stay as they are.

## Tests

- Direct dump: the sample raw hash and the two byte counts, `--size` alone, and `unavailable`.
- One fresh backup and one skip resume: the same Backup ID (raw manifest sha) and the same size string. A manifest with the raw lines removed shows `unavailable` and not the gzip hash.
- Mutations `consent-gz-id` and `consent-gz-size` must fail that test.
- Host shots 08 and 09 use the new size string. One extra long value is a bounds assert and is not a new shot. Bounds stay hard-pass.

## Out of scope

Backup, gzip, verify-pass, extract, and resume control flow. Fonts, icons, and the QR table. Frame installer build, full `make test`, push.
