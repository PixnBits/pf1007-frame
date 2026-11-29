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
EGON_LEN_OFF = 0x10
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

    if len(data) < EGON_MAGIC_OFF + len(EGON_MAGIC):
        problems.append("file too short for eGON magic (bytes 4..12)")
    elif data[EGON_MAGIC_OFF : EGON_MAGIC_OFF + 8] != EGON_MAGIC:
        problems.append("bytes 4..12 are %r, want b'eGON.BT0'" % (data[EGON_MAGIC_OFF:EGON_MAGIC_OFF + 8],))

    if len(data) < EGON_LEN_OFF + 4:
        problems.append("file too short for eGON length at 0x10")
    else:
        hdr_len = struct.unpack_from("<I", data, EGON_LEN_OFF)[0]
        if hdr_len > EGON_LEN_LIMIT:
            problems.append(
                "eGON length %#x exceeds %#x (SPL must end before U-Boot proper at 40 KiB)"
                % (hdr_len, EGON_LEN_LIMIT)
            )
        # BROM loads `length` bytes. Binman 0xff pad to 0x8000 is not SRAM.
        loaded_n = min(hdr_len, SPL_WINDOW, len(data))
        spl_end = last_nonzero_end(data[:loaded_n])
        if spl_end > SRAM_LIMIT:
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
        "eGON length %s (limit %#x)"
        % ("%#x" % hdr_len if hdr_len is not None else "unknown", EGON_LEN_LIMIT)
    )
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
