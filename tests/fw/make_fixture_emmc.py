#!/usr/bin/env python3
"""Build a synthetic eMMC image, backup, and malformed parser inputs.

Nothing here is vendor firmware. File bytes are deterministic and short.
Requires mke2fs. Does not mount, loop, or open a block device.
"""
import gzip
import hashlib
import os
import random
import struct
import subprocess
import sys

WIFI = (
    "aic_userconfig_8800dc.txt",
    "fmacfw_calib_8800dc_h_u02.bin",
    "fmacfw_patch_8800dc_h_u02.bin",
    "fmacfw_patch_tbl_8800dc_h_u02.bin",
    "fw_adid_8800dc_u02h.bin",
    "fw_patch_8800dc_u02h.bin",
    "fw_patch_table_8800dc_u02h.bin",
)

PAIR_TEST = struct.pack("<IIII", 0x10, 1, 0x20, 2)
PAIR_OTHER = struct.pack("<II", 0x30, 3)


def blob(name):
    rng = random.Random(name)
    return bytes(rng.getrandbits(8) for _ in range(64))


def build_scriptbin():
    text = b"test_variant\0"
    nwords = (len(text) + 3) // 4
    padded = text + b"\0" * (nwords * 4 - len(text))
    buf = bytearray(96 + len(padded))
    struct.pack_into("<IIII", buf, 0, 1, 0, 1, 2)
    buf[16:24] = b"ctp_para"
    struct.pack_into("<II", buf, 48, 1, 14)
    buf[56:64] = b"ctp_name"
    struct.pack_into("<II", buf, 88, 24, (2 << 16) | nwords)
    buf[96:96 + len(padded)] = padded
    return bytes(buf)


def build_elf(bad_sym=None):
    shstr = bytearray(b"\0")

    def add_name(text):
        off = len(shstr)
        shstr.extend(text.encode("ascii") + b"\0")
        return off

    names = {}
    for text in (".data", ".rodata", ".rel.data", ".symtab", ".strtab", ".shstrtab"):
        names[text] = add_name(text)

    rodata = bytearray(48)
    rodata[0:13] = b"test_variant\0"
    rodata[16:22] = b"other\0"
    rodata[24:40] = PAIR_TEST
    rodata[40:48] = PAIR_OTHER

    data = bytearray(28)
    struct.pack_into("<I", data, 0, 0)
    struct.pack_into("<I", data, 4, 0)
    struct.pack_into("<I", data, 8, 2)
    struct.pack_into("<I", data, 12, 24)
    struct.pack_into("<I", data, 16, 16)
    struct.pack_into("<I", data, 20, 1)
    struct.pack_into("<I", data, 24, 40)

    sym = bytearray(32)
    sym[16 + 12] = 3
    struct.pack_into("<H", sym, 16 + 14, 2)

    sym_index = 50 if bad_sym else 1
    rinfo = (sym_index << 8) | 2
    rel = b"".join(struct.pack("<II", off, rinfo) for off in (4, 12, 16, 24))
    strtab = b"\0"

    chunks = (
        (".data", bytes(data)),
        (".rodata", bytes(rodata)),
        (".rel.data", rel),
        (".symtab", bytes(sym)),
        (".strtab", strtab),
        (".shstrtab", bytes(shstr)),
    )
    body = bytearray()
    off = 52
    offsets = {}
    for name, content in chunks:
        while off % 4:
            body.append(0)
            off += 1
        offsets[name] = off
        body.extend(content)
        off += len(content)
    while off % 4:
        body.append(0)
        off += 1
    shoff = off

    def shdr(name_off, typ, flags, addr, offset, size, link, info, align, entsize):
        return struct.pack(
            "<IIIIIIIIII",
            name_off, typ, flags, addr, offset, size, link, info, align, entsize,
        )

    shdrs = b"".join((
        shdr(0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
        shdr(names[".data"], 1, 3, 0, offsets[".data"], len(data), 0, 0, 4, 0),
        shdr(names[".rodata"], 1, 2, 0, offsets[".rodata"], len(rodata), 0, 0, 4, 0),
        shdr(names[".rel.data"], 9, 0, 0, offsets[".rel.data"], len(rel), 4, 1, 4, 8),
        shdr(names[".symtab"], 2, 0, 0, offsets[".symtab"], len(sym), 5, 2, 4, 16),
        shdr(names[".strtab"], 3, 0, 0, offsets[".strtab"], len(strtab), 0, 0, 1, 0),
        shdr(names[".shstrtab"], 3, 0, 0, offsets[".shstrtab"], len(shstr), 0, 0, 1, 0),
    ))
    ehdr = bytearray(52)
    ehdr[0:4] = b"\x7fELF"
    ehdr[4] = 1
    ehdr[5] = 1
    ehdr[6] = 1
    struct.pack_into("<H", ehdr, 16, 1)
    struct.pack_into("<H", ehdr, 18, 40)
    struct.pack_into("<I", ehdr, 20, 1)
    struct.pack_into("<I", ehdr, 32, shoff)
    struct.pack_into("<H", ehdr, 40, 52)
    struct.pack_into("<H", ehdr, 46, 40)
    struct.pack_into("<H", ehdr, 48, 7)
    struct.pack_into("<H", ehdr, 50, 6)
    return bytes(ehdr) + bytes(body) + shdrs


def put_ent(sec, slot, typ, start, count):
    off = 446 + slot * 16
    sec[off + 4] = typ & 0xFF
    struct.pack_into("<II", sec, off + 8, start, count)
    sec[510] = 0x55
    sec[511] = 0xAA


def set_fat12(fat, clus, val):
    off = clus + (clus // 2)
    if clus & 1:
        fat[off] = (fat[off] & 0x0F) | ((val & 0x0F) << 4)
        fat[off + 1] = (val >> 4) & 0xFF
    else:
        fat[off] = val & 0xFF
        fat[off + 1] = (fat[off + 1] & 0xF0) | ((val >> 8) & 0x0F)


def dir_ent(name83, attr, cluster, size):
    raw = bytearray(32)
    raw[0:11] = name83.encode("ascii")
    raw[11] = attr
    struct.pack_into("<H", raw, 26, cluster)
    struct.pack_into("<I", raw, 28, size)
    return bytes(raw)


def build_fat16(script):
    """FAT16 volume. 512-byte sectors, one sector per cluster, 4085 clusters."""
    sectors = 4103
    vol = bytearray(sectors * 512)
    vol[0:3] = b"\xeb\x3c\x90"
    vol[3:11] = b"PF1007  "
    struct.pack_into("<H", vol, 11, 512)
    vol[13] = 1
    struct.pack_into("<H", vol, 14, 1)
    vol[16] = 1
    struct.pack_into("<H", vol, 17, 16)
    struct.pack_into("<H", vol, 19, sectors)
    vol[21] = 0xF8
    struct.pack_into("<H", vol, 22, 16)
    vol[510] = 0x55
    vol[511] = 0xAA
    fat = 512
    struct.pack_into("<H", vol, fat + 0, 0xFFF8)
    struct.pack_into("<H", vol, fat + 2, 0xFFFF)
    struct.pack_into("<H", vol, fat + 4, 0xFFFF)
    root = 17 * 512
    ent = dir_ent("SCRIPT  BIN", 0x20, 2, len(script))
    vol[root:root + 32] = ent
    data = 18 * 512
    vol[data:data + len(script)] = script
    return bytes(vol)


def build_fat12_loop():
    sectors = 5
    vol = bytearray(sectors * 512)
    vol[0:3] = b"\xeb\x3c\x90"
    struct.pack_into("<H", vol, 11, 512)
    vol[13] = 1
    struct.pack_into("<H", vol, 14, 1)
    vol[16] = 1
    struct.pack_into("<H", vol, 17, 16)
    struct.pack_into("<H", vol, 19, sectors)
    vol[21] = 0xF8
    struct.pack_into("<H", vol, 22, 1)
    vol[510] = 0x55
    vol[511] = 0xAA
    fat = bytearray(512)
    set_fat12(fat, 0, 0xFF8)
    set_fat12(fat, 1, 0xFFF)
    set_fat12(fat, 2, 3)
    set_fat12(fat, 3, 2)
    vol[512:1024] = fat
    vol[2 * 512:2 * 512 + 32] = dir_ent("LOOP    BIN", 0x20, 2, 1536)
    return bytes(vol)


def build_fat12_sub():
    sectors = 6
    vol = bytearray(sectors * 512)
    vol[0:3] = b"\xeb\x3c\x90"
    struct.pack_into("<H", vol, 11, 512)
    vol[13] = 1
    struct.pack_into("<H", vol, 14, 1)
    vol[16] = 1
    struct.pack_into("<H", vol, 17, 16)
    struct.pack_into("<H", vol, 19, sectors)
    vol[21] = 0xF8
    struct.pack_into("<H", vol, 22, 1)
    vol[510] = 0x55
    vol[511] = 0xAA
    fat = bytearray(512)
    set_fat12(fat, 0, 0xFF8)
    set_fat12(fat, 1, 0xFFF)
    set_fat12(fat, 2, 0xFFF)
    set_fat12(fat, 3, 0xFFF)
    vol[512:1024] = fat
    vol[2 * 512:2 * 512 + 32] = dir_ent("SUB        ", 0x10, 2, 0)
    payload = b"hello"
    vol[3 * 512:3 * 512 + 32] = dir_ent("FILE    TXT", 0x20, 3, len(payload))
    vol[4 * 512:4 * 512 + len(payload)] = payload
    return bytes(vol)


def build_mbr_loop():
    sectors = 128
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x0F, 64, 64)
    disk[0:512] = mbr
    ebr = bytearray(512)
    put_ent(ebr, 0, 0x83, 1, 8)
    put_ent(ebr, 1, 0x05, 0, 8)
    disk[64 * 512:65 * 512] = ebr
    return bytes(disk)


def write_ext4(image_path, tree):
    subprocess.check_call([
        "mke2fs", "-q", "-F", "-t", "ext4", "-O", "^has_journal", "-L", "system",
        "-d", tree, image_path, "4M",
    ])
    size = os.path.getsize(image_path)
    if size % 512 != 0:
        raise SystemExit("ext4 image is not a whole number of sectors")
    return size // 512


def build(outdir):
    os.makedirs(outdir, exist_ok=True)
    script = build_scriptbin()
    ko = build_elf()
    fat = build_fat16(script)
    if len(fat) != 4103 * 512:
        raise SystemExit("unexpected FAT size")

    tree = os.path.join(outdir, "tree")
    mod = os.path.join(tree, "vendor", "modules")
    os.makedirs(mod, exist_ok=True)
    for name in WIFI:
        path = os.path.join(mod, name)
        with open(path, "wb") as fh:
            fh.write(blob(name))
    ko_path = os.path.join(mod, "gslX680new.ko")
    with open(ko_path, "wb") as fh:
        fh.write(ko)

    ext4_path = os.path.join(outdir, "system.ext4")
    ext4_sectors = write_ext4(ext4_path, tree)
    with open(ext4_path, "rb") as fh:
        ext4 = fh.read()

    ext_base = 4264
    p7_start = ext_base + 33
    disk_sectors = p7_start + ext4_sectors
    ext_size = disk_sectors - ext_base
    disk = bytearray(disk_sectors * 512)

    mbr = bytearray(512)
    put_ent(mbr, 0, 0x83, 64, 32)
    put_ent(mbr, 1, 0x06, 128, len(fat) // 512)
    put_ent(mbr, 2, 0x83, 4232, 32)
    put_ent(mbr, 3, 0x0F, ext_base, ext_size)
    disk[0:512] = mbr
    disk[128 * 512:128 * 512 + len(fat)] = fat

    def write_ebr(at, logical_type, logical_start, logical_size, link_start, link_size):
        ebr = bytearray(512)
        put_ent(ebr, 0, logical_type, logical_start, logical_size)
        if link_size:
            put_ent(ebr, 1, 0x05, link_start, link_size)
        else:
            ebr[510] = 0x55
            ebr[511] = 0xAA
        disk[at * 512:(at + 1) * 512] = ebr

    write_ebr(ext_base, 0x83, 1, 8, 16, 16)
    write_ebr(ext_base + 16, 0x83, 1, 8, 32, 16)
    write_ebr(ext_base + 32, 0x83, 1, ext4_sectors, 0, 0)
    disk[p7_start * 512:p7_start * 512 + len(ext4)] = ext4

    img = os.path.join(outdir, "emmc-user.img")
    with open(img, "wb") as fh:
        fh.write(disk)

    gz_path = os.path.join(outdir, "emmc-user.img.gz")
    gz = gzip.compress(disk, mtime=0)
    with open(gz_path, "wb") as fh:
        fh.write(gz)
    digest = hashlib.sha256(gz).hexdigest()
    with open(os.path.join(outdir, "MANIFEST.txt"), "w", encoding="ascii") as fh:
        fh.write("%s  emmc-user.img.gz\n" % digest)

    with open(os.path.join(outdir, "script.bin"), "wb") as fh:
        fh.write(script)
    with open(os.path.join(outdir, "gslX680new.ko"), "wb") as fh:
        fh.write(ko)
    os.makedirs(os.path.join(outdir, "expected"), exist_ok=True)
    with open(os.path.join(outdir, "expected", "test_variant.fw"), "wb") as fh:
        fh.write(PAIR_TEST)
    with open(os.path.join(outdir, "expected", "other.fw"), "wb") as fh:
        fh.write(PAIR_OTHER)

    lines = [
        "p1 64 32 83",
        "p2 128 %d 06" % (len(fat) // 512),
        "p3 4232 32 83",
        "p4 %d %d 0f" % (ext_base, ext_size),
        "p5 %d 8 83" % (ext_base + 1),
        "p6 %d 8 83" % (ext_base + 17),
        "p7 %d %d 83" % (p7_start, ext4_sectors),
    ]
    with open(os.path.join(outdir, "mbr-expect.txt"), "w", encoding="ascii") as fh:
        fh.write("\n".join(lines) + "\n")

    dirform = os.path.join(outdir, "dirform")
    dmod = os.path.join(dirform, "vendor", "modules")
    os.makedirs(dmod, exist_ok=True)
    for name in WIFI:
        src = os.path.join(mod, name)
        dst = os.path.join(dmod, name)
        with open(src, "rb") as inp, open(dst, "wb") as out:
            out.write(inp.read())
    with open(os.path.join(dmod, "gslX680new.ko"), "wb") as fh:
        fh.write(ko)
    with open(os.path.join(dirform, "script.bin"), "wb") as fh:
        fh.write(script)

    bad = os.path.join(outdir, "bad")
    os.makedirs(bad, exist_ok=True)
    with open(os.path.join(bad, "trunc.ko"), "wb") as fh:
        fh.write(ko[:60])
    with open(os.path.join(bad, "badrel.ko"), "wb") as fh:
        fh.write(build_elf(bad_sym=True))
    with open(os.path.join(bad, "mbr-loop.img"), "wb") as fh:
        fh.write(build_mbr_loop())
    with open(os.path.join(bad, "fat-loop.img"), "wb") as fh:
        fh.write(build_fat12_loop())
    with open(os.path.join(bad, "fat12-sub.img"), "wb") as fh:
        fh.write(build_fat12_sub())
    print(outdir)


def main(argv):
    if len(argv) != 2:
        print("usage: make_fixture_emmc.py OUTDIR", file=sys.stderr)
        return 2
    build(argv[1])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
