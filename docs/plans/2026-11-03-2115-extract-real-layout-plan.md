# Read short eMMC layouts in place

## Goal
`extract-firmware.sh` reads a short raw image whose partition table and boot package match a legacy layout: one primary entry runs past the end of the file, the system ext4 is large, the bootloader FAT BPB claims more sectors than its partition, and `script.bin` sits in the boot package rather than in a FAT file. The image is not copied and is not written.

## Wrong if
A partition that starts at or past EOF is accepted. A needed byte past EOF or outside its partition is read. The system ext4 is copied out, or `debugfs` is passed `-w` or opened without a byte offset. An oversized BPB is rejected when the bytes actually read sit inside the partition. `script.bin` is taken from a hard-coded byte offset, or a boot package with a bad magic, align, length, overlap, `uboot_length`, checksum, or script is accepted. An existing safety check (device path, symlink, temp-name rename, `O_NOFOLLOW`) is dropped.

## Decisions
- `fwtool mbr` clamps a partition whose start is inside the image and whose end is past EOF, prints the clamped sector count, and appends `clamped`. Start at or past EOF stays `partition exceeds image`. Wrapping adds and overlapping ranges stay errors. Arithmetic is 64-bit.
- The shell does not copy partitions and does not apply the old 131072-sector cap. It keeps a partition only when `fwtool ext4` reports the label `system`. The superblock is the 1 KiB at byte 1024 of the partition. The filesystem size must fit in the clamped partition (`ext4 exceeds partition`). A filesystem whose end is past the image fails with `past end of image` before that size check.
- `debugfs -c -R` opens `IMAGE?offset=<bytes>`. `-w` is never passed. Without `-w`, debugfs opens the filesystem read-only; `-c` does not itself block writes. The existing `-c` anchor stays.
- `fwtool fat` takes an optional sector start and count. The BPB may claim a larger volume. Reserved sectors, FATs, the root directory, and each cluster that is read must lie in that window (`outside partition`) and in the image (`past end of image`). An oversized BPB prints `oversized BPB` on stderr. The two-argument form is unchanged: the window is the whole file.
- `fwtool bootpkg IMG [BYTE_OFFSET]` reads `spare_boot_ctrl_head` at sector 38192 unless a sector-aligned byte offset is given. It does not scan. Magic, power-of-two `align_size`, `length` (multiple of align, inside the image, not overlapping an MBR partition), `uboot_length < length`, and the stamp checksum `0x5F0A6C39` are required. The tail from `uboot_length` to `length` is `script.bin`. The script header parsed today is a section count plus three version words, not a byte length, so the tail is not trimmed. `ctp_para` / `ctp_name` must parse. The shell uses the boot package only when no FAT `script.bin` was found.

## Verify
Docker-free, serial: `tests/fw/*.sh`, `tests/check_image_gates.sh`, `tools/check_image_gate_mutations.sh`, and a host `cc -Wall -Wextra -Werror` of `tools/fw/*.c`. The real-layout fixture is a sparse file of at least 1 GiB apparent size. New checks have mutation anchors caught by a test that runs the tool. No image build, no docker, no device.
