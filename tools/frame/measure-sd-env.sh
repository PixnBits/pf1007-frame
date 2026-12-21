#!/bin/sh
# Read-only look at a directory that stands in for the FAT report partition (PFREPORT, p4).
# Prints a text report. Does not create or replace files.
# The owner runs this later, only after an explicit yes for that frame.
# See docs/SD-ENV-MEASURE.md. Agents do not run it on a frame.
set -eu
exec python3 - "$@" << 'PY'
import os
import re
import stat
import sys
import zlib

SHOW = (
    "bootcmd",
    "boot_slot",
    "bootcount",
    "upgrade_available",
    "rollback",
    "pf_emmc_boot0",
    "bootdelay",
)
ENV_SIZE = 0x10000


def finish_unmeasured(reason):
    print("RESULT unmeasured %s" % reason)
    sys.exit(1)


def hide_value(name):
    low = name.lower()
    return "pass" in low or "key" in low or "secret" in low


def component_blocked(part):
    if part.startswith("mmcblk") or part.startswith("nvme"):
        return True
    if re.fullmatch(r"sd[a-z](\d+)?", part):
        return True
    if re.fullmatch(r"loop\d+", part):
        return True
    if re.fullmatch(r"dm-\d+", part):
        return True
    return False


def logical_path(raw):
    if not raw or "\x00" in raw:
        finish_unmeasured("refused")
    path = os.path.abspath(raw)
    parts = []
    for part in path.split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            if parts:
                parts.pop()
            continue
        parts.append(part)
    return "/" + "/".join(parts)


def walk_refused(path):
    # mutation-anchor: sd-measure-dev
    if path == "/dev" or path.startswith("/dev/"):
        return True
    # mutation-anchor: sd-measure-dev-end
    # mutation-anchor: sd-measure-proc
    if path == "/proc" or path.startswith("/proc/"):
        return True
    # mutation-anchor: sd-measure-proc-end
    # mutation-anchor: sd-measure-sys
    if path == "/sys" or path.startswith("/sys/"):
        return True
    # mutation-anchor: sd-measure-sys-end
    cur = "/"
    for part in [p for p in path.split("/") if p]:
        # mutation-anchor: sd-measure-block
        if component_blocked(part):
            return True
        # mutation-anchor: sd-measure-block-end
        # The first stat path has to be absolute. A relative name misses later components.
        nxt = ("/" + part) if cur == "/" else cur + "/" + part
        try:
            st = os.lstat(nxt)
        except OSError:
            return False
        mode = st.st_mode
        # mutation-anchor: sd-measure-symlink
        if stat.S_ISLNK(mode):
            return True
        # mutation-anchor: sd-measure-symlink-end
        if stat.S_ISBLK(mode) or stat.S_ISCHR(mode):
            return True
        cur = nxt
    return False


def parse_pairs(data):
    # mutation-anchor: sd-measure-parse
    idx = data.find(b"\x00\x00")
    if idx < 0:
        return False, []
    body = data[:idx]
    tail = data[idx + 2 :]
    if any(b != 0 for b in tail):
        return False, []
    pairs = []
    if body:
        for part in body.split(b"\x00"):
            if b"=" not in part or part.startswith(b"="):
                return False, []
            key, val = part.split(b"=", 1)
            if not key:
                return False, []
            try:
                ks = key.decode("utf-8")
                vs = val.decode("utf-8")
            except UnicodeDecodeError:
                return False, []
            pairs.append((ks, vs))
    return True, pairs
    # mutation-anchor: sd-measure-parse-end


def read_env(path):
    flags = os.O_RDONLY
    if hasattr(os, "O_NOFOLLOW"):
        flags |= os.O_NOFOLLOW
    fd = os.open(path, flags)
    try:
        chunks = []
        while True:
            buf = os.read(fd, 65536)
            if not buf:
                break
            chunks.append(buf)
        return b"".join(chunks)
    finally:
        os.close(fd)


def show_var(name, value):
    if hide_value(name) or name not in SHOW:
        print("var %s" % name)
        return
    shown = value.replace("\r", "?").replace("\n", "?")
    print("var %s=%s" % (name, shown))


def report_env(path, label):
    blob = read_env(path)
    size = len(blob)
    if size < 4:
        crc_ok = False
        parse_ok = False
        pairs = []
    else:
        crc = int.from_bytes(blob[:4], "little")
        data = blob[4:]
        # mutation-anchor: sd-measure-crc
        crc_ok = (zlib.crc32(data) & 0xFFFFFFFF) == crc
        # mutation-anchor: sd-measure-crc-end
        parse_ok, pairs = parse_pairs(data)
    # mutation-anchor: sd-measure-size
    size_ok = size == ENV_SIZE
    # mutation-anchor: sd-measure-size-end
    print("env %s" % label)
    print("size %s" % size)
    print("crc %s" % ("ok" if crc_ok else "bad"))
    print("parse %s" % ("ok" if parse_ok else "bad"))
    for name, value in pairs:
        show_var(name, value)
    return size, crc_ok, parse_ok, size_ok


def main():
    # mutation-anchor: sd-measure-write
    # read-only
    # mutation-anchor: sd-measure-write-end
    args = sys.argv[1:]
    if not args:
        args = ["/boot"]
    if len(args) != 1:
        finish_unmeasured("usage")
    path = logical_path(args[0])
    if walk_refused(path):
        finish_unmeasured("refused")
    try:
        st = os.lstat(path)
    except OSError:
        finish_unmeasured("missing")
    if stat.S_ISLNK(st.st_mode) or stat.S_ISBLK(st.st_mode) or stat.S_ISCHR(st.st_mode):
        finish_unmeasured("refused")
    if not stat.S_ISDIR(st.st_mode):
        finish_unmeasured("not-a-directory")
    print("directory %s" % path)
    names = sorted(os.listdir(path))
    envs = []
    for name in names:
        child = path + "/" + name
        try:
            cst = os.lstat(child)
        except OSError:
            print("file %s unreadable" % name)
            continue
        if stat.S_ISLNK(cst.st_mode):
            print("symlink %s" % name)
            continue
        if stat.S_ISREG(cst.st_mode):
            print("file %s %s" % (name, cst.st_size))
            if name == "uboot.env" or name.endswith(".env"):
                envs.append((name, child))
        elif stat.S_ISDIR(cst.st_mode):
            print("dir %s" % name)
        else:
            print("other %s" % name)
    uboot = None
    for name, child in envs:
        if name == "uboot.env":
            uboot = child
    # mutation-anchor: sd-measure-missing
    if uboot is None:
        finish_unmeasured("missing")
    # mutation-anchor: sd-measure-missing-end
    try:
        ust = os.lstat(uboot)
    except OSError:
        finish_unmeasured("missing")
    if stat.S_ISLNK(ust.st_mode) or not stat.S_ISREG(ust.st_mode):
        finish_unmeasured("refused")
    size, crc_ok, parse_ok, size_ok = report_env(uboot, "uboot.env")
    for name, child in envs:
        if name == "uboot.env":
            continue
        try:
            est = os.lstat(child)
        except OSError:
            continue
        if stat.S_ISLNK(est.st_mode) or not stat.S_ISREG(est.st_mode):
            continue
        report_env(child, name)
    crc_word = "ok" if crc_ok else "bad"
    print(
        "RESULT sd-env-location=%s size=%s crc=%s name=uboot.env"
        % (uboot, size, crc_word)
    )
    if crc_ok and parse_ok and size_ok:
        sys.exit(0)
    sys.exit(1)


if __name__ == "__main__":
    main()
PY
