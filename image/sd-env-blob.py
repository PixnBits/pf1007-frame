#!/usr/bin/env python3
# Deterministic non-redundant env_t for the SD FAT file uboot.env.
# Usage: sd-env-blob.py INITIAL_ENV OUT
# INITIAL_ENV is the u-boot-initial-env text (one key=value per line).
# CRC32 covers the data bytes. Pairs are NUL-separated and end in a
# double NUL, then zeros out to ENV_SIZE-4. No flags byte. No timestamps.
# The packed file is a measurable non-empty env. It is not the source of
# bootcmd: WRITEABLE_LIST rejects unlisted names on FAT import, and
# ENV_APPEND keeps the compiled-in default. An empty pair list is refused.
# The text must still contain bootcmd so the packed bytes are that
# compiled default text, not an empty environment.
import os
import stat
import sys
import zlib

SIZE = 0x10000


def refuse(path):
    sys.stderr.write("refuse %s\n" % path)
    return 1


def check_path(path):
    if path == "/dev" or path.startswith("/dev/"):
        return refuse(path)
    if os.path.lexists(path):
        st = os.lstat(path)
        if stat.S_ISLNK(st.st_mode) or stat.S_ISBLK(st.st_mode) or stat.S_ISCHR(st.st_mode):
            return refuse(path)
        if not stat.S_ISREG(st.st_mode):
            sys.stderr.write("refuse non-regular %s\n" % path)
            return 1
    return 0


def parse_initial(path):
    if path == "/dev" or path.startswith("/dev/"):
        sys.exit(refuse(path))
    if os.path.islink(path) or not os.path.isfile(path):
        sys.stderr.write("need a regular file: %s\n" % path)
        sys.exit(1)
    pairs = []
    have_bootcmd = False
    with open(path, "r", encoding="ascii", newline="\n") as fh:
        for raw in fh:
            line = raw.rstrip("\n")
            if line.endswith("\r"):
                line = line[:-1]
            if not line:
                continue
            if "=" not in line:
                sys.stderr.write("not key=value: %s\n" % line)
                sys.exit(1)
            key, val = line.split("=", 1)
            if not key or "\0" in key or "\0" in val:
                sys.stderr.write("bad pair\n")
                sys.exit(1)
            if key == "bootcmd":
                have_bootcmd = True
            pairs.append((key, val))
    if not pairs:
        sys.stderr.write("refusing empty environment\n")
        sys.exit(1)
    if not have_bootcmd:
        sys.stderr.write("initial env has no bootcmd\n")
        sys.exit(1)
    return pairs


def blob(pairs):
    raw = b"\0".join(("%s=%s" % (k, v)).encode("ascii") for k, v in pairs) + b"\0"
    body = bytearray(SIZE - 4)
    if len(raw) > len(body):
        sys.stderr.write("pairs do not fit\n")
        sys.exit(1)
    body[: len(raw)] = raw
    crc = zlib.crc32(bytes(body)) & 0xFFFFFFFF
    return crc.to_bytes(4, "little") + bytes(body)


def main():
    if len(sys.argv) != 3:
        sys.stderr.write("usage: sd-env-blob.py INITIAL_ENV OUT\n")
        return 2
    src, path = sys.argv[1], sys.argv[2]
    if check_path(path) != 0:
        return 1
    data = blob(parse_initial(src))
    if len(data) != SIZE:
        return 1
    flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC
    if hasattr(os, "O_NOFOLLOW"):
        flags |= os.O_NOFOLLOW
    fd = os.open(path, flags, 0o644)
    try:
        wrote = 0
        while wrote < len(data):
            n = os.write(fd, data[wrote:])
            if n <= 0:
                return 1
            wrote += n
        os.fsync(fd)
    finally:
        os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
