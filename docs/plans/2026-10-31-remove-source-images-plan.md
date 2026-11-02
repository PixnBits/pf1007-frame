# Remove a source's image files

Goal: `be_source_remove(id, 0)` deletes that source's image files from the frame photo directory. `be_source_remove(id, 1)` does not.

Wrong if: a kept file, another source's file, or a file still named by another source is unlinked; a symlink is followed; a name with `/`, `..`, `.`, empty, or NUL is used as a path; a crash brings the files or the index rows back; the keep-photos call changes.

## Decisions

- Ownership is `<photo>/sources/index`, one `id<TAB>name` line. `name` is one component. The reserved id `kept` is a reference, not a source directory that remove deletes.
- Bytes live in `<photo>/sources/<id>/`, the source's own directory. A shared file is one regular file in one source directory, named again by another id (or by `kept`). Removing a source drops only its lines. The file is unlinked only when the index no longer names it.
- The open slideshow is told to drop those landscape paths, including the photo on screen and the prefetched neighbour, in the same call. The catalog lists a file under `sources/<id>/` only while the index still names its `.json`. Top-level renditions are unchanged.
- `keep_photos` 1 is the previous host behaviour: delete the secret, set the flag, leave the row, write no tombstone, unlink nothing. The share-link keep path still only writes the cache marker.
- The frame `be_source_remove` used to return not implemented. It now follows the same keep and delete rules. The confirm button still calls `be_source_drop`. With the box off, that also deletes indexed files. No screen copy changes. The box still defaults off.

## Crash order

1. Write `<photo>/sources/<id>/tombstone` with the safe names this source owns. `fsync` the file, then `fsync` that directory.
2. Mark the source removed in `<photo>/sources/index`: write a temp file in `sources/`, `fsync` it, `rename` over the index, `fsync` the `sources` directory. Lines for other ids, including `kept`, stay.
3. Tell the open show to drop landscape paths that this source no longer shares.
4. Unlink the tombstone's names. The directory fd is `open` of the photo directory and `openat` of `sources` and of `<id>`, each `O_DIRECTORY|O_NOFOLLOW`. A name is unlinked only with `unlinkat` on that source fd after `fstatat(..., AT_SYMLINK_NOFOLLOW)` shows a regular file. Names that contain `/`, `\`, `..`, `.`, or NUL, or that are empty, are not passed to `unlinkat`. A symlink is left in place. A name another index line still has is left in place. If that index cannot be read, the tombstone stays and nothing further is unlinked. `fsync` the source directory after those unlinks.
5. `unlinkat` the tombstone and `fsync` the source directory again.

`be_init` runs step 2 through step 5 again when a tombstone is still there. `ENOENT` on a name is success. The source row is removed if it is still in `sources.txt`. A second run with no tombstone does nothing.

`PF_TEST` can stop after step 1, or after the first exclusive unlink in step 4. The next `be_init` finishes the rest. The frame build has no hook.

## Tests

Host checks in `pf1007-test` and `pf1007-asan`: shared file kept; other source kept; kept file and the keep call kept; exclusive files gone and their rendition bytes gone from the usage count. Usage follows the catalog, so the checks also stat the files. The open show and a fresh catalog omit the removed source, including current and next. Re-init leaves no files and no index lines. Symlink and `..` / `/` / `.` / empty / NUL names do not touch the outside file. Stop-after-tombstone and stop-after-one-unlink both finish on the next init.

## Out of scope

The fetcher still writes flat renditions and `synology.index`. It does not append `sources/index`. Device scripts, `third_party`, and mainline init are unchanged.
