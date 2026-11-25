# Firmware

Release images do not ship vendor Wi-Fi or touch firmware. Those files stay
off the image. The first-boot installer (issue 63) places them on the frame.
End users do not download firmware and do not run a host tool.

## Developer images

`tools/dev/extract-firmware.sh` reads a raw image, a gzip backup plus
`MANIFEST.txt`, or a directory. It refuses a block device, a character
device, and any `/dev` path, and it does not write the source. Canonical
source and output paths must not be equal or nested. Wifi files are copied
to a temporary name in the output directory and then renamed into place. A
symlinked output directory or a symlinked `silead/` is refused. A symlink
already sitting on a destination name is replaced, not followed. The header
in that script says the installer does this on the frame for end users.

`MANIFEST.txt` for a gzip backup starts with the sha256 of the gzip file,
two spaces, the gzip size, two spaces, and the gzip basename. Later lines
may be `raw_sha256=` and `raw_bytes=` for the uncompressed image, and
`gz_hashed_mtime=` for the mtime of the gzip when that hash was taken. The gzip
check matches the basename line only.

Pass the output directory as `PF_FIRMWARE_DIR` on the make command line
(an absolute path). An environment value is refused. The build checks it
with `tools/fw/check-firmware.sh`, copies the manifest-named files to
`p1/firmware/` (keeping a `silead/` subdirectory), and writes
`PF_NO_FIRMWARE=0` and `PF_FIRMWARE=dev-supplied` into `BUILDINFO`. Release
`BUILDINFO` does not gain that firmware line. The boot-partition step
rebuilds `p1/` and copies those files again, so the SD image keeps them.

Dev firmware output is `out/image-devfw/`, or `out/image-devconsole-devfw/`
when the dev console is also on. `out/image/` stays a release tree. Output
directories are canonicalized (`out/./image` and a trailing slash become
`out/image`). A symlink at `out/`, at the requested output, or at any of
the four image output names is refused. Inside an output directory, a symlink
at `p1/`, `initramfs/`, `sd-p2/`, or `sd-work/` is refused, and so is anything
under `p1/` or `sd-p2/` that is not a regular file or a directory. A gate
failure in `gen.sh` or `pack-boot.sh` removes that tree's `p1/`.
`mk-sd-image.sh` runs the release gates before docker and packages
`p1/firmware` only from the two named dev-firmware directories. A dev
firmware card image is a file directly in that dev output directory. A path
under `out/image/` or `out/image-devconsole/`, including another filename or
a subdirectory, is refused. The build prints:

```
DEV FIRMWARE BUILD: contains vendor firmware. Never publish.
```

`PF_FIRMWARE_DIR` together with an explicit `PF_NO_FIRMWARE` is an error.
Unset `PF_NO_FIRMWARE` still means a release build. Any other value is refused.

`extract-firmware.sh` reads partition bytes in place. It does not copy a
partition out of the image. A partition whose start is inside the image and
whose end is past the end of the file is clamped to the image and noted.
A partition that starts at LBA 0 overlaps the partition table and is refused.
A partition that starts at or past the end of the file is refused, and so is
a needed read that would pass the end of the image or leave its own partition.

The extended entry only locates extended boot records. Its declared size is
not a data range. Overlap is between data ranges: a primary that is not
extended, a logical partition, and the single sector of each extended boot
record. Those ranges must not overlap each other. A logical may start or end
past the extended entry's declared size. A primary may sit inside that
declared range. The next boot record is at the extended start plus the link's
relative start. A logical starts at its boot record's LBA plus that entry's
relative start. A repeated boot-record LBA is refused, and so is a chain
longer than the logical cap. The boot package must not overlap a data range.
Sitting inside the extended container is not an overlap.

The system volume is the ext4 filesystem whose superblock label is `system`.
`fwtool ext4` reads that superblock at byte 1024 of the partition and refuses
a filesystem larger than the clamped partition. Before any file is copied,
`fwtool ext4map` reads that inode in place and refuses the extract when the
file is not a regular file, when its size is above 4 MiB, or when any block
in its map (extent leaves, extent index blocks, and classic direct and
indirect blocks) is outside the filesystem or the partition. The same check
covers each directory on the path. e2fsprogs 1.47.2 can open
`IMAGE?offset=<bytes>` and cannot limit how far a block pointer reads, so
the map is checked first and the partition is not copied. `debugfs -c -R`
then dumps only a file that passed that check. The output path in the
request is double-quoted, with `\` and `"` escaped, so a work directory
whose path contains a space stays one argument. `-w` is never passed.
Without `-w`, debugfs opens the filesystem read-only. `-c` does not itself
block writes. The 4 MiB cap is above the seven Wi-Fi blobs, the touch
module, and the touch blob this tool copies. Those files are far smaller
than 1 MiB. A sparse inode cannot grow the output past the cap.

Image mode is a raw image or a gzip backup. After the files are placed,
`check-firmware.sh` still prints its warnings. An unknown hash is then a
hard error: the placed files are removed and the command exits non-zero.
`PF_ALLOW_UNKNOWN_FIRMWARE=1` is the only opt-in. It keeps the warning and
the files. Directory mode, and any other caller of `check-firmware.sh`,
still treats an unknown hash as a warning and exits 0. A missing touch
blob stays a warning in every mode.

`fwtool fat` reads a FAT12 or FAT16 volume. An optional sector start and count
bound the read to that partition. The BIOS parameter block may claim more
sectors than the partition. Reserved sectors, the FAT, the root directory, and
each cluster that is actually read must lie inside the partition. A larger
claim prints `oversized BPB` and is not by itself an error.

`script.bin` is taken from a FAT file of that name when one is present.
Otherwise it is the tail of the legacy boot package at sector 38192 (byte
19554304). `fwtool bootpkg` does not scan for the package. An explicit byte
offset must be a multiple of 512. The package header carries the magic, a
power-of-two align size, the total length, and `uboot_length`. The script
header parsed by `fwtool scriptbin` is a section count and three version
words, not a byte length, so the bytes from `uboot_length` to the package
length are the script. The boot checksum is the sum of the package words with
the checksum field replaced by the stamp `0x5F0A6C39`. mtools and mcopy are
not used.

`fwtool` is a host and frame-static binary for the extract tool and the
installer. The installer packs it in the initramfs. Image mode of
`extract-firmware.sh` still turns an unknown hash into a hard error unless
`PF_ALLOW_UNKNOWN_FIRMWARE=1`. The installer calls `check-firmware.sh` as-is
(warn, exit 0) and continues.

## Installed system

After the card is removed, `pf-firmware-load.sh` loads `p1/firmware/` from
the boot disk before `pf-standalone.sh` starts. A missing touch blob is a
failure here, not a warning. An unknown hash, or any non-zero result from
`check-firmware.sh`, is also a failure. The screen is E-32 and the product
UI does not start. The checklist is [FRESH-INSTALL.md](FRESH-INSTALL.md).

## Checks

`image/firmware.sha256` lists known file hashes. A name may have more than
one hash. `tools/fw/check-firmware.sh` applies the same rules the installer
will use:

| Case | Result |
|---|---|
| Hash matches | silent, exit 0 |
| Name known, hash unknown | `check-firmware.sh` prints `WARNING: unknown firmware hash <file> <sha256>; continuing`, exits 0, and records the warning. Image mode of `extract-firmware.sh` then exits non-zero and removes the files it placed, unless `PF_ALLOW_UNKNOWN_FIRMWARE=1` |
| Required Wi-Fi file missing | dev build fails |
| Touch file `silead/gsl_m86_hd.fw` missing | `WARNING: missing touch firmware silead/gsl_m86_hd.fw; continuing`, exit 0 |

`PF_FIRMWARE_MANIFEST`, when set, replaces the default manifest path.

The cpio list never carries vendor firmware. In a dev image, only
`p1/firmware/` under that image's output directory may hold it. A release
tree also rejects a `p1/firmware` directory and any file whose name or sha256
appears in the manifest, including sources named in `initramfs/list.txt` and
the contents of `uInitrd`.
