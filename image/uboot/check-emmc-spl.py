#!/usr/bin/env python3
"""Check an eMMC U-Boot combined image (real or synthetic).

The image is written at 8 KiB (0x2000). SPL occupies the first 0x8000
bytes of the file (U-Boot proper at 40 KiB on disk). Env starts at 0xF0000.
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

EGON_MAGIC = b"eGON.BT0"
EGON_MAGIC_OFF = 4
EGON_SUM_OFF = 0xC
EGON_LEN_OFF = 0x10
# tools/mksunxiboot.c:20 STAMP_VALUE. include/sunxi_image.h BROM_STAMP_VALUE.
EGON_STAMP = 0x5F0A6C39
# Header is larger than a sector. 0x200 is the MMC block the BROM accepts.
EGON_MIN_LEN = 0x200
# tools/mksunxiboot.c:56 BLOCK_SIZE. NAND BROM wants 8 KiB; MMC wants 512.
# The tool aligns to 8 KiB. Real images are 0x6000, which is 3 * 0x2000.
EGON_ALIGN = 0x2000
# arch/arm/dts/sunxi-u-boot.dtsi pad-byte = <0xff>, blob min-size 0x8000.
PAD_BYTE = 0xFF
SPL_WINDOW = 0x8000
SRAM_LIMIT = 0x5E00
EGON_LEN_LIMIT = 0x8000
UBOOT_PROPER_OFF = 0x8000
IMAGE_OFF = 0x2000
ENV_OFF = 0xF0000
IH_MAGIC = 0x27051956
FDT_MAGIC = 0xD00DFEED


def last_nonzero_end(buf: bytes) -> int:
    for i in range(len(buf) - 1, -1, -1):
        if buf[i]:
            return i + 1
    return 0


def egon_checksum(data: bytes, length: int) -> tuple[int, int]:
    """Allwinner sum: little-endian u32 words in [0, length), with the
    word at 0xC replaced by the stamp, mod 2^32. tools/mksunxiboot.c:23-45.
    Returns (stored, computed).
    """
    total = 0
    for off in range(0, length, 4):
        if off == EGON_SUM_OFF:
            word = EGON_STAMP
        else:
            word = struct.unpack_from("<I", data, off)[0]
        total = (total + word) & 0xFFFFFFFF
    stored = struct.unpack_from("<I", data, EGON_SUM_OFF)[0]
    return stored, total


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: check-emmc-spl.py <bin>", file=sys.stderr)
        return 2
    path = Path(argv[1])
    if path.is_symlink() or not path.is_file():
        print("check-emmc-spl: need a regular file: %s" % path, file=sys.stderr)
        return 1
    data = path.read_bytes()
    problems: list[str] = []

    hdr_len = None
    spl_end = None
    stored_sum = None
    want_sum = None

    if len(data) < EGON_MAGIC_OFF + len(EGON_MAGIC):
        problems.append("file too short for eGON magic (bytes 4..12)")
    elif data[EGON_MAGIC_OFF : EGON_MAGIC_OFF + 8] != EGON_MAGIC:
        problems.append("bytes 4..12 are %r, want b'eGON.BT0'" % (data[EGON_MAGIC_OFF:EGON_MAGIC_OFF + 8],))

    if len(data) < EGON_LEN_OFF + 4:
        problems.append("file too short for eGON length at 0x10")
    else:
        hdr_len = struct.unpack_from("<I", data, EGON_LEN_OFF)[0]
        if hdr_len == 0:
            problems.append("eGON length is 0")
        elif hdr_len < EGON_MIN_LEN:
            problems.append(
                "eGON length %#x is below minimum %#x" % (hdr_len, EGON_MIN_LEN)
            )
        if hdr_len % EGON_ALIGN != 0:
            problems.append(
                "eGON length %#x is not a multiple of %#x (tools/mksunxiboot.c BLOCK_SIZE)"
                % (hdr_len, EGON_ALIGN)
            )
        if hdr_len > len(data):
            problems.append(
                "eGON length %#x exceeds file size %#x" % (hdr_len, len(data))
            )
        if hdr_len > EGON_LEN_LIMIT:
            problems.append(
                "eGON length %#x exceeds %#x (SPL must end before U-Boot proper at 40 KiB)"
                % (hdr_len, EGON_LEN_LIMIT)
            )
        length_ok = (
            hdr_len >= EGON_MIN_LEN
            and hdr_len % EGON_ALIGN == 0
            and hdr_len <= len(data)
            and hdr_len <= EGON_LEN_LIMIT
            and hdr_len % 4 == 0
        )
        if length_ok:
            stored_sum, want_sum = egon_checksum(data, hdr_len)
            if stored_sum != want_sum:
                problems.append(
                    "eGON checksum stored %#x, want %#x "
                    "(tools/mksunxiboot.c gen_check_sum, stamp %#x)"
                    % (stored_sum, want_sum, EGON_STAMP)
                )
            # Declared length must cover the SPL. Binman pads [length, 0x8000)
            # with 0xff. Any other byte there is code the header hid.
            pad_end = min(SPL_WINDOW, len(data))
            if hdr_len < pad_end:
                pad = data[hdr_len:pad_end]
                if any(b != PAD_BYTE for b in pad):
                    problems.append(
                        "bytes [%#x, %#x) are not 0xff padding; eGON length "
                        "does not cover the SPL (arch/arm/dts/sunxi-u-boot.dtsi pad-byte)"
                        % (hdr_len, pad_end)
                    )
            # BROM loads `length` bytes. The 0xff pad is outside that window.
            loaded_n = min(hdr_len, SPL_WINDOW, len(data))
            spl_end = last_nonzero_end(data[:loaded_n])
            if spl_end > SRAM_LIMIT:
                problems.append(
                    "SPL end %#x exceeds SRAM limit %#x (image/ubuild-inner.sh SD check)"
                    % (spl_end, SRAM_LIMIT)
                )
        elif hdr_len > 0 and len(data) > 0:
            loaded_n = min(hdr_len, SPL_WINDOW, len(data))
            spl_end = last_nonzero_end(data[:loaded_n])
            if 0 < hdr_len <= EGON_LEN_LIMIT and spl_end > SRAM_LIMIT:
                problems.append(
                    "SPL end %#x exceeds SRAM limit %#x (image/ubuild-inner.sh SD check)"
                    % (spl_end, SRAM_LIMIT)
                )

    if len(data) < UBOOT_PROPER_OFF + 4:
        problems.append("file too short for U-Boot proper header at %#x" % UBOOT_PROPER_OFF)
    else:
        magic = struct.unpack_from(">I", data, UBOOT_PROPER_OFF)[0]
        if magic not in (IH_MAGIC, FDT_MAGIC):
            problems.append(
                "U-Boot proper magic at %#x is 0x%08x, want 0x%08x (uImage) or 0x%08x (FIT/FDT)"
                % (UBOOT_PROPER_OFF, magic, IH_MAGIC, FDT_MAGIC)
            )

    placed = IMAGE_OFF + len(data)
    if placed > ENV_OFF:
        problems.append(
            "0x2000+len(file)=%#x exceeds env start %#x (docs/EMMC-INSTALL.md:51-53)"
            % (placed, ENV_OFF)
        )

    print(
        "SPL end %s (limit %#x)"
        % ("%#x" % spl_end if spl_end is not None else "unknown", SRAM_LIMIT)
    )
    print(
        "eGON length %s (limit %#x, align %#x, min %#x)"
        % (
            "%#x" % hdr_len if hdr_len is not None else "unknown",
            EGON_LEN_LIMIT,
            EGON_ALIGN,
            EGON_MIN_LEN,
        )
    )
    if stored_sum is not None and want_sum is not None:
        print("eGON checksum stored %#x (want %#x)" % (stored_sum, want_sum))
    else:
        print("eGON checksum unknown")
    print("pad byte %#x after the declared length through %#x" % (PAD_BYTE, SPL_WINDOW))
    print(
        "total %d bytes, 0x2000+size=%#x (limit %#x)"
        % (len(data), placed, ENV_OFF)
    )

    if problems:
        for p in problems:
            print("check-emmc-spl: %s" % p, file=sys.stderr)
        return 1
    print("check-emmc-spl ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
