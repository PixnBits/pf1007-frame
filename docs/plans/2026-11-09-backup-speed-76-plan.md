# Backup speed (#76)

Fail closed. Do not gunzip the whole user image, do not drop pass1 == pass2 == zcat, do not invent a hash, and do not write a scratch file larger than the extract prefix. The eMMC stays read-only.

1. **Prefix extract.** `pf_extract` decompresses only `min(raw_bytes, PF_EXTRACT_PREFIX_BYTES)` (default 1342177280, 1280 MiB; stock system p7 ends at byte 1195376640). `gzip -dc | head -c N` ignores gzip's SIGPIPE. The work file must be exactly N bytes or the step is E-08 "short read of the backup". `truncate -s` then makes the logical size `raw_bytes` so fwtool still sees the full image. `raw_bytes` comes from MANIFEST.txt when `pf_manifest_bytes_ok` accepts it, else `PF_EMMC_BYTES`, else E-08. `pf_space_check` runs first for N + 64 MiB (E-03). A system partition past the prefix keeps E-08 and names the prefix size. `PF_EXTRACT_MODE=real` is unchanged.

2. **Step 1 is Getting ready.** Progress key `ready`, painted with `pf_progress ready` before identify and layout. `pf_space_before` and `PF_STEP=space` stay. The manifest-without-backup.done path still paints verify and still skips pass1 and pass2.

3. **Time hints.** ready about 1 min, pass1 about 15 min, pass2 about 30 min, verify about 20 min, extract about 2 min. The keep line says about 70 minutes. Re-measure on the frame after this lands. r13 was pass1 19.8 min, pass2 about 28 min, verify about 20 min, extract 14.7 min.

4. **Recorded gzip hash.** Verify hashes the gzip on the way into `gzip -dc` by omitting streamstat `-o` (stdout). `-o -` is a file named `-` and is not used. `PF_GZ_SHA` / `PF_GZ_BYTES` are exported only when the stat sha is 64 lowercase hex and the byte count equals `wc -c`. The manifest uses those values only after the same check, and records `gz_hashed_mtime`. Otherwise it runs sha256sum. Later boots skip sha256sum of the gzip only when that mtime still matches, the size matches, `PF_FORCE_REHASH` is not 1, and `verify.fail` is absent. Silent bit-rot that keeps size and mtime is the residual risk.

5. **Smaller p3 inode table.** `pf_mke2fs_backup_argv` adds `-i 8388608`. BusyBox 1.37 accepts `-N` and ignores it. With `-b 4096` this ratio is 16 inodes per group (one inode block) from 4 GiB through 64 GiB. `-F`, the label, the magic check, and E-18 stay.
