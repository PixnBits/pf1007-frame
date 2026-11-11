# sha256-armv4

**CISO REVIEW REQUIRED: third-party assembly in an install-gating hash.**

`streamstat` hashes the eMMC on pass 1, pass 2, and verify. Those digests decide whether a backup is kept. The frame build links the block function generated from this file. It is third-party assembly, not the portable C in `tools/fw/streamstat.c`. Do not treat that path as accepted until CISO review says so.

## Provenance

| | |
|---|---|
| Tarball | `linux` in `image/sources.lock`: `linux-6.12.113.tar.xz` |
| Tarball sha256 | `e09b6727e5c521253f0d41694900b9c38fb7604db7d35238a8197aa9f7de2428` |
| Member | `linux-6.12.113/arch/arm/crypto/sha256-armv4.pl` |
| Member sha256 | `f11c3219afa4b775112b56c3511ec19a4159b575120e3703e7a768dc69b1ede1` |
| Vendored copy | `third_party/sha256-armv4/sha256-armv4.pl` (byte-identical to the member) |

The file's own `SPDX-License-Identifier: GPL-2.0` header is the licence. Andy Polyakov relicensed this OpenSSL/CRYPTOGAMS code under GPL-2.0. The original OpenSSL and CRYPTOGAMS headers stay in the file. Nothing else from the kernel tree is vendored.

`tests/check_sha256_asm_pin.sh` checks the vendored file against `third_party/LOCK`. When `out/src-cache/linux` or `$PF_SRC_CACHE/linux` is present, it also checks the tarball against `image/sources.lock` and compares `tar -xOf` of the member to the vendored file. It does not download.

## How the `.S` is generated

The script writes the assembly itself. Its output argument must be a single path component matching `word.ext` (`^\w[\w\-]*\.\w+$`). A path with a directory is ignored, and the bytes spill to stdout. The build therefore runs:

```sh
mkdir -p out/gen
cd out/gen && perl ../../third_party/sha256-armv4/sha256-armv4.pl sha256-core.S
```

That command is deterministic: the script copies its own comment header and emits instructions. It does not stamp a time or a path. The Makefile runs it twice and `cmp`s the two files before keeping `out/gen/sha256-core.S`.

The frame link assembles that file with the same toolchain as the rest of the frame build:

```text
-D__KERNEL__ -D__LINUX_ARM_ARCH__=7
-march=armv7-a -marm -mfpu=neon -mfloat-abi=hard
-Wa,--noexecstack
```

`-D__KERNEL__` drops the OpenSSL `arm_arch.h` probe and the ARMv8 crypto extension. The kernel branch sets `__ARM_MAX_ARCH__` to 7, so both `sha256_block_data_order` and `sha256_block_data_order_neon` are assembled. `-marm` keeps the integer path in ARM state (the toolchain's default Thumb would set `__thumb2__`). `-Wa,--noexecstack` adds a non-executable `.note.GNU-stack`.

C calls:

```c
void sha256_block_data_order(uint32_t state[8], const unsigned char *data, size_t nblocks);
void sha256_block_data_order_neon(uint32_t state[8], const unsigned char *data, size_t nblocks);
```

`nblocks` is a block count (the kernel glue's third argument). `state` is eight host-endian words, the same layout as the portable C state. The NEON routine uses q0–q3 and q8–q12 only, which AAPCS treats as caller-saved.

The host `out/host/streamstat` binary is portable C. The asm is compiled only with `-DPF_SHA256_ARMV7`.

## Known-answer test

Host (portable C only):

```sh
make out/host/streamstat
./out/host/streamstat --selftest
```

Expected stdout:

```text
impl=c ok
```

Frame image, from the installer dev console (`PF_DEV_CONSOLE=1` on `ttyGS0`). Release builds have no shell. The binary is `/usr/bin/streamstat`, installed by `image/initramfs/list.txt.in`.

```sh
/usr/bin/streamstat --selftest
```

Expected stdout on the A33 (Cortex-A7, NEON):

```text
impl=c ok
impl=arm ok
impl=neon ok
```

If the CPU has no NEON, the last line is `impl=neon skipped (no HWCAP_NEON)` and the exit status is still 0. Any `FAIL` line is a bad hash path. The command does not read stdin and does not write a file.

The on-host ARM run of that same command is `tests/fw/test_streamstat_armv7.sh`. It cross-builds `out/kat/streamstat-arm` in the pinned frame image and runs it with `qemu-arm -cpu cortex-a7` in the pinned `pf1007-qemu-kat` image (`--network none`). Cortex-A7 is the A33's core, and this QEMU defines `HWCAP_NEON` for it.

## Speed on the frame

QEMU instruction timing is not the device. Time a few hundred megabytes on the frame, then divide. This is a timing run. Correctness is `--selftest`.

```sh
dd if=/dev/zero bs=1048576 count=256 status=none \
  | /usr/bin/streamstat -o /dev/null -s /tmp/streamstat.stat
```

`bytes=` is in the stat file. At the 816 MHz A33 clock, cycles per byte is `elapsed_seconds * 816000000 / bytes`. The stat file's last line is `impl=neon` when NEON was used.

The 64 MiB self-test stream (not the `dd` above) is defined in `tools/fw/streamstat.c` (`kat_stream`). Seed `0xC0FFEE01`, xorshift32 (`x ^= x<<13; x ^= x>>17; x ^= x<<5`), and a zero byte wherever `index % 9973 < 2500`. The xorshift low byte can also be zero, so the non-zero count is smaller than the number of xorshift steps (50285817). The recorded digest and non-zero count were computed once on the host: the same loop was compiled to `/tmp/katgen`, its stdout was passed to `sha256sum`, and the non-zero count was printed on stderr. A Python `hashlib` loop produced the same pair. Digest `1046642938b3953ffdebcc09046cfe21c76b49c418254b64593a1b47c9bd2852`, non-zero `50089733`.
