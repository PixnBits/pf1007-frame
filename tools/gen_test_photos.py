#!/usr/bin/env python3
"""Synthetic JPEGs for the pre-scaler and the test runner.

Writes several sizes, EXIF dates, and orientations 1/3/6/8 into out/.
A corrupt file is included. Nothing here is a real photograph.
"""

import os
import sys

from PIL import Image


def put16(buf, off, value):
    buf[off] = value & 255
    buf[off + 1] = (value >> 8) & 255


def put32(buf, off, value):
    buf[off] = value & 255
    buf[off + 1] = (value >> 8) & 255
    buf[off + 2] = (value >> 16) & 255
    buf[off + 3] = (value >> 24) & 255


def app1(orientation, datetime):
    """Little-endian APP1 matching photo/exif.c pf_exif_app1."""
    raw = datetime.encode("ascii")[:19]
    dt = raw + b"\x00" * (20 - len(raw))
    body = bytearray(128)
    body[0:2] = b"II"
    put16(body, 2, 42)
    put32(body, 4, 8)
    put16(body, 8, 2)
    put16(body, 10, 0x0112)
    put16(body, 12, 3)
    put32(body, 14, 1)
    put16(body, 18, orientation)
    exif_ifd = 38
    put16(body, 22, 0x8769)
    put16(body, 24, 4)
    put32(body, 26, 1)
    put32(body, 30, exif_ifd)
    put32(body, 34, 0)
    put16(body, exif_ifd, 1)
    put16(body, exif_ifd + 2, 0x9003)
    put16(body, exif_ifd + 4, 2)
    put32(body, exif_ifd + 6, 20)
    str_off = exif_ifd + 2 + 12 + 4
    put32(body, exif_ifd + 10, str_off)
    put32(body, exif_ifd + 14, 0)
    body[str_off:str_off + 20] = dt
    tiff_n = str_off + 20
    seg_len = 6 + tiff_n + 2
    out = bytearray(b"\xff\xe1")
    out.append((seg_len >> 8) & 255)
    out.append(seg_len & 255)
    out += b"Exif\x00\x00"
    out += body[:tiff_n]
    return bytes(out)


def write_jpeg(path, size, color, orientation, datetime):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.new("RGB", size, color).save(path, "JPEG", quality=90)
    data = open(path, "rb").read()
    if data[:2] != b"\xff\xd8":
        raise SystemExit("jpeg missing SOI: " + path)
    open(path, "wb").write(data[:2] + app1(orientation, datetime) + data[2:])


def main():
    dest = sys.argv[1] if len(sys.argv) > 1 else "out/test-photos"
    os.makedirs(dest, exist_ok=True)
    write_jpeg(
        os.path.join(dest, "wide.jpg"),
        (4000, 3000),
        (30, 70, 140),
        1,
        "2024:07:04 12:00:00",
    )
    write_jpeg(
        os.path.join(dest, "tall.jpg"),
        (3000, 4000),
        (140, 70, 30),
        6,
        "2024:03:15 09:30:00",
    )
    write_jpeg(
        os.path.join(dest, "hd.jpg"),
        (1920, 1080),
        (20, 120, 60),
        3,
        "2024:01:02 00:00:00",
    )
    write_jpeg(
        os.path.join(dest, "small.jpg"),
        (640, 480),
        (90, 90, 40),
        8,
        "2023:11:20 18:45:00",
    )
    write_jpeg(
        os.path.join(dest, "Lake", "one.jpg"),
        (640, 480),
        (40, 40, 40),
        1,
        "2024:07:04 12:00:00",
    )
    open(os.path.join(dest, "corrupt.jpg"), "wb").write(b"this is not a jpeg\n")
    print("wrote", dest)


if __name__ == "__main__":
    main()
