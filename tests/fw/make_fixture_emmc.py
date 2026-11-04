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
    write_bounds_fixtures(outdir, script, ext4, disk, p7_start)
    write_guard_fixtures(outdir, ext4)
    print(outdir)


STAMP = 0x5F0A6C39
BOOT_SEC = 38192


def boot_checksum(blob):
    data = bytearray(blob)
    if len(data) < 16 or len(data) % 4 != 0:
        raise SystemExit("boot package length")
    struct.pack_into("<I", data, 12, STAMP)
    total = 0
    for i in range(0, len(data), 4):
        total = (total + struct.unpack_from("<I", data, i)[0]) & 0xFFFFFFFF
    return total


def make_bootpkg(script, align, length, uboot_length, magic=b"uboot\x00\x00\x00",
                 bad_sum=False, script_bytes=None):
    if script_bytes is None:
        script_bytes = script
    pkg = bytearray(length)
    struct.pack_into("<I", pkg, 0, 0xEA000000)
    pkg[4:12] = magic
    struct.pack_into("<I", pkg, 16, align)
    struct.pack_into("<I", pkg, 20, length)
    struct.pack_into("<I", pkg, 24, uboot_length)
    pkg[28:36] = b"1.00\x00\x00\x00\x00"
    pkg[36:44] = b"sun8i\x00\x00\x00"
    if uboot_length < length and script_bytes:
        end = uboot_length + len(script_bytes)
        if end > length:
            raise SystemExit("script does not fit in boot package")
        pkg[uboot_length:end] = script_bytes
    csum = boot_checksum(pkg)
    if bad_sum:
        csum = (csum + 1) & 0xFFFFFFFF
    struct.pack_into("<I", pkg, 12, csum)
    return bytes(pkg)


def write_at(path, size, chunks):
    fd = os.open(path, os.O_RDWR | os.O_CREAT | os.O_TRUNC, 0o644)
    try:
        os.ftruncate(fd, size)
        for off, data in chunks:
            os.pwrite(fd, data, off)
    finally:
        os.close(fd)


def mbr_bytes(parts):
    sec = bytearray(512)
    for slot, (typ, start, count) in enumerate(parts):
        put_ent(sec, slot, typ, start, count)
    if not parts:
        sec[510] = 0x55
        sec[511] = 0xAA
    return bytes(sec)


def build_fat16_window(payload, file_sectors, tot32, cluster, name83):
    vol = bytearray(file_sectors * 512)
    vol[0:3] = b"\xeb\x3c\x90"
    vol[3:11] = b"PF1007  "
    struct.pack_into("<H", vol, 11, 512)
    vol[13] = 1
    struct.pack_into("<H", vol, 14, 1)
    vol[16] = 1
    struct.pack_into("<H", vol, 17, 16)
    struct.pack_into("<H", vol, 19, 0)
    vol[21] = 0xF8
    struct.pack_into("<H", vol, 22, 16)
    struct.pack_into("<I", vol, 32, tot32)
    vol[510] = 0x55
    vol[511] = 0xAA
    struct.pack_into("<H", vol, 512 + 0, 0xFFF8)
    struct.pack_into("<H", vol, 512 + 2, 0xFFFF)
    struct.pack_into("<H", vol, 512 + cluster * 2, 0xFFFF)
    if payload is not None:
        vol[17 * 512:17 * 512 + 32] = dir_ent(name83, 0x20, cluster, len(payload))
        data_off = (18 + (cluster - 2)) * 512
        if data_off + len(payload) > len(vol):
            raise SystemExit("FAT payload is outside the written volume")
        vol[data_off:data_off + len(payload)] = payload
    return bytes(vol)


def ext4_inflate(ext4):
    sb = 1024
    magic = struct.unpack_from("<H", ext4, sb + 0x38)[0]
    if magic != 0xEF53:
        raise SystemExit("fixture ext4 magic")
    logb = struct.unpack_from("<I", ext4, sb + 0x18)[0]
    bsize = 1024 << logb
    blocks = struct.unpack_from("<I", ext4, sb + 4)[0]
    hi = struct.unpack_from("<I", ext4, sb + 0x150)[0]
    if hi != 0:
        raise SystemExit("fixture ext4 block count does not fit in 32 bits")
    if blocks * bsize != len(ext4):
        raise SystemExit("fixture ext4 size does not match the superblock")
    patched = bytearray(ext4)
    struct.pack_into("<I", patched, sb + 4, blocks + 1)
    return bytes(patched), bsize


def write_bounds_fixtures(outdir, script, ext4, disk, p7_start):
    bad = os.path.join(outdir, "bad")
    with open(os.path.join(bad, "mbr-clamp.img"), "wb") as fh:
        fh.write(mbr_image_sectors([(0x0B, 90, 50)], 100))
    with open(os.path.join(bad, "mbr-start-past.img"), "wb") as fh:
        fh.write(mbr_image_sectors([(0x83, 150, 10)], 100))
    with open(os.path.join(bad, "mbr-at-eof.img"), "wb") as fh:
        fh.write(mbr_image_sectors([(0x83, 100, 5)], 100))
    with open(os.path.join(bad, "mbr-overlap.img"), "wb") as fh:
        fh.write(mbr_image_sectors([(0x83, 10, 30), (0x83, 20, 20)], 100))

    outside = build_fat16_window(script, 4103, 16412, 200, "SCRIPT  BIN")
    outside_sectors = 128 + 4103
    outside_disk = bytearray(outside_sectors * 512)
    outside_disk[0:512] = mbr_bytes([(0x06, 128, 100)])
    outside_disk[128 * 512:128 * 512 + len(outside)] = outside
    with open(os.path.join(bad, "fat-outside.img"), "wb") as fh:
        fh.write(outside_disk)

    over = build_fat16_window(script, 4103, 16412, 2, "SCRIPT  BIN")
    with open(os.path.join(outdir, "fat-oversize.img"), "wb") as fh:
        fh.write(over)

    patched, bsize = ext4_inflate(ext4)
    part_sectors = len(ext4) // 512
    over_start = 64
    over_size = over_start * 512 + len(patched) + 2 * bsize
    write_at(os.path.join(bad, "ext4-oversize.img"), over_size, [
        (0, mbr_bytes([(0x83, over_start, part_sectors)])),
        (over_start * 512, patched),
    ])
    with open(os.path.join(bad, "ext4-oversize.txt"), "w", encoding="ascii") as fh:
        fh.write("%d %d\n" % (over_start, part_sectors))

    label = bytearray(disk)
    name_off = p7_start * 512 + 1024 + 0x78
    if bytes(label[name_off:name_off + 6]) != b"system":
        raise SystemExit("fixture volume name")
    label[name_off:name_off + 16] = b"other" + b"\x00" * 11
    with open(os.path.join(bad, "label-other.img"), "wb") as fh:
        fh.write(label)
    trunc_at = p7_start * 512 + 65536
    with open(os.path.join(bad, "trunc-system.img"), "wb") as fh:
        fh.write(disk[:trunc_at])

    small = make_bootpkg(script, 0x100, 0x200, 0x100)
    write_at(os.path.join(bad, "boot-default.img"), BOOT_SEC * 512 + len(small), [
        (0, mbr_bytes([])),
        (BOOT_SEC * 512, small),
    ])
    write_at(os.path.join(bad, "boot-offset.img"), 65536 + len(small), [
        (0, mbr_bytes([])),
        (65536, small),
    ])
    write_at(os.path.join(bad, "boot-bad-mbr.img"), BOOT_SEC * 512 + len(small), [
        (BOOT_SEC * 512, small),
    ])
    fix_boot_mbr(
        os.path.join(bad, "boot-bad-magic.img"),
        make_bootpkg(script, 0x100, 0x200, 0x100, magic=b"nope\x00\x00\x00\x00"))
    fix_boot_mbr(
        os.path.join(bad, "boot-bad-align.img"),
        make_bootpkg(script, 0x6000, 0x6000, 0x2000))
    fix_boot_mbr(
        os.path.join(bad, "boot-bad-length.img"),
        make_bootpkg(script, 0x1000, 0x1800, 0x1000))
    past = bytearray(512)
    past[0:48] = make_bootpkg(script, 0x1000, 0x8000, 0x2000)[:48]
    past[510] = 0x55
    past[511] = 0xAA
    with open(os.path.join(bad, "boot-past-eof.img"), "wb") as fh:
        fh.write(past)
    overlap = bytearray(make_bootpkg(script, 0x1000, 0x1000, 0x200))
    sec = bytearray(overlap[:512])
    put_ent(sec, 0, 0x06, 1, 8)
    overlap[:512] = sec
    struct.pack_into("<I", overlap, 12, boot_checksum(overlap))
    with open(os.path.join(bad, "boot-overlap.img"), "wb") as fh:
        fh.write(overlap)
    uboot_bad = make_bootpkg(script, 0x1000, 0x1000, 0x1000, script_bytes=b"")
    fix_boot_mbr(os.path.join(bad, "boot-bad-uboot.img"), uboot_bad)
    fix_boot_mbr(
        os.path.join(bad, "boot-bad-sum.img"),
        make_bootpkg(script, 0x100, 0x200, 0x100), bad_sum=True)
    script_bad = make_bootpkg(script, 0x100, 0x200, 0x100, script_bytes=b"\x00" * 16)
    fix_boot_mbr(os.path.join(bad, "boot-bad-script.img"), script_bad)
    align0 = make_bootpkg(script, 0, 0x200, 0x100)
    # align 0 is rejected before the length modulo. Checksum still matches the bytes.
    fix_boot_mbr(os.path.join(bad, "boot-align0.img"), align0)
    write_layout_fixtures(outdir, script, ext4)


def mbr_image_sectors(parts, sectors):
    disk = bytearray(sectors * 512)
    disk[0:512] = mbr_bytes(parts)
    return bytes(disk)


def fix_boot_mbr(path, pkg, bad_sum=False):
    """Keep a signature-only MBR in the first sector and a checksum of those bytes."""
    data = bytearray(pkg)
    if len(data) < 512:
        data.extend(b"\x00" * (512 - len(data)))
    data[510] = 0x55
    data[511] = 0xAA
    csum = boot_checksum(data)
    if bad_sum:
        csum = (csum + 1) & 0xFFFFFFFF
    struct.pack_into("<I", data, 12, csum)
    with open(path, "wb") as fh:
        fh.write(data)


def ebr_sector(logical_type, logical_rel, logical_size, link_rel, link_size):
    """One EBR. Entry 0 is the logical. Entry 1 links the next EBR, or is empty."""
    sec = bytearray(512)
    if logical_size:
        put_ent(sec, 0, logical_type, logical_rel, logical_size)
    if link_size:
        put_ent(sec, 1, 0x05, link_rel, link_size)
    else:
        sec[510] = 0x55
        sec[511] = 0xAA
    return bytes(sec)


def chain_ebr_chunks(ext_base, logicals):
    """EBRs at ext_base, +1, +2, ... logicals are (abs_start, size, type).

    The link's relative start is the next EBR's offset from ext_base. Its size
    is the next logical's size. The last link is empty. Logical start is
    EBR_LBA + relative start.
    """
    chunks = []
    n = len(logicals)
    for i, (abs_start, size, typ) in enumerate(logicals):
        lba = ext_base + i
        rel = abs_start - lba
        if rel < 0:
            raise SystemExit("logical starts before its EBR")
        if i + 1 < n:
            link_rel = i + 1
            link_size = logicals[i + 1][1]
        else:
            link_rel = 0
            link_size = 0
        chunks.append((lba * 512, ebr_sector(typ, rel, size, link_rel, link_size)))
    return chunks


def build_chain_long():
    """65th EBR visit. Records sit at sectors 1..64 and each link steps forward."""
    sectors = 128
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 1, 100)
    disk[0:512] = mbr
    for k in range(1, 65):
        ebr = bytearray(512)
        put_ent(ebr, 1, 0x05, k, 1)
        disk[k * 512:(k + 1) * 512] = ebr
    return bytes(disk)


def build_chain_cycle():
    """EBR at 32 links to 48, and that record links back to 32."""
    sectors = 128
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 32, 64)
    disk[0:512] = mbr
    disk[32 * 512:33 * 512] = ebr_sector(0x83, 8, 4, 16, 4)
    disk[48 * 512:49 * 512] = ebr_sector(0x83, 8, 4, 0, 4)
    return bytes(disk)


def build_ebr_extra():
    sectors = 64
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 16, 32)
    disk[0:512] = mbr
    ebr = bytearray(ebr_sector(0x83, 4, 4, 0, 0))
    put_ent(ebr, 2, 0x83, 1, 1)
    disk[16 * 512:17 * 512] = ebr
    return bytes(disk)


def build_ebr_data_link():
    sectors = 64
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 16, 32)
    disk[0:512] = mbr
    disk[16 * 512:17 * 512] = ebr_sector(0x83, 4, 4, 0, 0)
    ebr = bytearray(disk[16 * 512:17 * 512])
    put_ent(ebr, 1, 0x83, 8, 4)
    disk[16 * 512:17 * 512] = ebr
    return bytes(disk)


def build_ebr_bad_sig():
    sectors = 64
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 16, 32)
    disk[0:512] = mbr
    disk[16 * 512:17 * 512] = ebr_sector(0x83, 4, 4, 8, 4)
    return bytes(disk)


def build_logical_overlap():
    """Two logicals, 40+20 and 50+10, share sectors."""
    sectors = 128
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 10, 100)
    disk[0:512] = mbr
    disk[10 * 512:11 * 512] = ebr_sector(0x83, 30, 20, 1, 10)
    disk[11 * 512:12 * 512] = ebr_sector(0x83, 39, 10, 0, 0)
    return bytes(disk)


def build_logical_primary():
    """Primary 40+20 sits inside the extended range and meets logical 50+10."""
    sectors = 128
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 10, 100)
    put_ent(mbr, 1, 0x83, 40, 20)
    disk[0:512] = mbr
    disk[10 * 512:11 * 512] = ebr_sector(0x83, 40, 10, 0, 0)
    return bytes(disk)


def build_logical_ebr():
    """Logical relative start 0 occupies its own EBR sector."""
    sectors = 80
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 10, 50)
    disk[0:512] = mbr
    disk[10 * 512:11 * 512] = ebr_sector(0x83, 0, 8, 0, 0)
    return bytes(disk)


def build_legacy_shape(script):
    """Small table with the same shape as a legacy extended layout.

    Extended entry at sector 1, size 30 (covers 1..31). EBRs at 1 and 2.
    FAT primary and a one-sector boot package sit inside that range. One
    logical sits past the declared end. The following primary runs past EOF.
    """
    sectors = 50
    ext_base = 1
    ext_size = 30
    fat_start = 8
    fat_size = 4
    log_a = 20
    log_a_size = 4
    log_b = 40
    log_b_size = 4
    p0 = 44
    claim = 100
    boot_sec = 16
    pkg = make_bootpkg(script, 0x100, 0x200, 0x100)
    if len(pkg) != 512:
        raise SystemExit("legacy boot package is not one sector")
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x0B, p0, claim)
    put_ent(mbr, 1, 0x06, fat_start, fat_size)
    put_ent(mbr, 2, 0x05, ext_base, ext_size)
    disk[0:512] = mbr
    for off, blob in chain_ebr_chunks(ext_base, [
        (log_a, log_a_size, 0x83),
        (log_b, log_b_size, 0x83),
    ]):
        disk[off:off + len(blob)] = blob
    disk[boot_sec * 512:boot_sec * 512 + len(pkg)] = pkg
    expect = "\n".join([
        "p1 %d %d 0b clamped" % (p0, sectors - p0),
        "p2 %d %d 06" % (fat_start, fat_size),
        "p3 %d %d 05" % (ext_base, ext_size),
        "p5 %d %d 83" % (log_a, log_a_size),
        "p6 %d %d 83" % (log_b, log_b_size),
    ]) + "\n"
    return bytes(disk), expect, boot_sec * 512


def build_boot_overlap_ebr(script):
    """Package at sector 15 covers the EBR at sector 16. Checksum is not reached."""
    pkg = bytearray(make_bootpkg(script, 0x200, 0x400, 0x200))
    sectors = 48
    disk = bytearray(sectors * 512)
    mbr = bytearray(512)
    put_ent(mbr, 0, 0x05, 16, 20)
    disk[0:512] = mbr
    disk[15 * 512:15 * 512 + len(pkg)] = pkg
    disk[16 * 512:17 * 512] = ebr_sector(0x83, 4, 4, 0, 0)
    return bytes(disk), 15 * 512


def write_boot_overlap_logical(path, ext4, script):
    """System ext4 plus a logical that covers the default boot-package sector."""
    pkg = make_bootpkg(script, 0x4000, 0x4000, 0x2000)
    pkg_sectors = len(pkg) // 512
    sys_start = 64
    sys_sectors = len(ext4) // 512
    ext_base = sys_start + sys_sectors + 16
    if ext_base >= BOOT_SEC:
        raise SystemExit("extended base covers the boot package")
    logical_size = pkg_sectors
    rel = BOOT_SEC - ext_base
    ext_size = (BOOT_SEC + logical_size) - ext_base
    end = BOOT_SEC + logical_size
    mbr = mbr_bytes([
        (0x83, sys_start, sys_sectors),
        (0x05, ext_base, ext_size),
    ])
    ebr = ebr_sector(0x83, rel, logical_size, 0, 0)
    write_at(path, end * 512, [
        (0, mbr),
        (sys_start * 512, ext4),
        (ext_base * 512, ebr),
        (BOOT_SEC * 512, pkg),
    ])


def write_layout_fixtures(outdir, script, ext4):
    bad = os.path.join(outdir, "bad")
    with open(os.path.join(bad, "mbr-chain-long.img"), "wb") as fh:
        fh.write(build_chain_long())
    with open(os.path.join(bad, "mbr-chain-cycle.img"), "wb") as fh:
        fh.write(build_chain_cycle())
    with open(os.path.join(bad, "mbr-ebr-extra.img"), "wb") as fh:
        fh.write(build_ebr_extra())
    with open(os.path.join(bad, "mbr-ebr-data-link.img"), "wb") as fh:
        fh.write(build_ebr_data_link())
    with open(os.path.join(bad, "mbr-ebr-bad-sig.img"), "wb") as fh:
        fh.write(build_ebr_bad_sig())
    with open(os.path.join(bad, "mbr-logical-overlap.img"), "wb") as fh:
        fh.write(build_logical_overlap())
    with open(os.path.join(bad, "mbr-logical-primary.img"), "wb") as fh:
        fh.write(build_logical_primary())
    with open(os.path.join(bad, "mbr-logical-ebr.img"), "wb") as fh:
        fh.write(build_logical_ebr())
    shape, expect, boot_off = build_legacy_shape(script)
    with open(os.path.join(outdir, "legacy-shape.img"), "wb") as fh:
        fh.write(shape)
    with open(os.path.join(outdir, "legacy-mbr-expect.txt"), "w", encoding="ascii") as fh:
        fh.write(expect)
    with open(os.path.join(outdir, "legacy-boot.txt"), "w", encoding="ascii") as fh:
        fh.write("%d\n" % boot_off)
    ebr_pkg, ebr_off = build_boot_overlap_ebr(script)
    with open(os.path.join(bad, "boot-overlap-ebr.img"), "wb") as fh:
        fh.write(ebr_pkg)
    with open(os.path.join(bad, "boot-overlap-ebr.txt"), "w", encoding="ascii") as fh:
        fh.write("%d\n" % ebr_off)
    write_boot_overlap_logical(os.path.join(bad, "boot-overlap-logical.img"), ext4, script)


def place_system_boot(path, ext4, boot_off, boot, extra_parts, size):
    start = 64
    parts = [(0x83, start, len(ext4) // 512)]
    parts.extend(extra_parts)
    chunks = [(0, mbr_bytes(parts)), (start * 512, ext4)]
    if boot is not None:
        chunks.append((boot_off, boot))
    write_at(path, size, chunks)


def build_real(outdir):
    os.makedirs(outdir, exist_ok=True)
    script = build_scriptbin()
    ko = build_elf()
    tree = os.path.join(outdir, "tree")
    mod = os.path.join(tree, "vendor", "modules")
    os.makedirs(mod, exist_ok=True)
    for name in WIFI:
        with open(os.path.join(mod, name), "wb") as fh:
            fh.write(blob(name))
    with open(os.path.join(mod, "gslX680new.ko"), "wb") as fh:
        fh.write(ko)
    os.makedirs(os.path.join(outdir, "expected"), exist_ok=True)
    with open(os.path.join(outdir, "expected", "test_variant.fw"), "wb") as fh:
        fh.write(PAIR_TEST)
    small_ext4 = os.path.join(outdir, "system-small.ext4")
    write_ext4(small_ext4, tree)
    with open(small_ext4, "rb") as fh:
        ext4 = fh.read()

    # Extended container at sector 1. Its declared end is the last logical's
    # start, so that logical lies past the container. EBRs are the next
    # consecutive sectors. The FAT primary and the boot package sit inside
    # the container. The type 0x0b primary starts where the last logical ends.
    fat_start = 73728
    fat_sectors = 4103
    ext_base = 1
    log_a = 131072
    log_a_size = 8
    sys_start = 131080
    sys_sectors = 2097152
    sys_end = sys_start + sys_sectors
    log_b = sys_end
    log_b_size = 8
    ext_size = log_b - ext_base
    p0_start = log_b + log_b_size
    tail = 16
    image_sectors = p0_start + tail
    logicals = [
        (log_a, log_a_size, 0x83),
        (sys_start, sys_sectors, 0x83),
        (log_b, log_b_size, 0x83),
    ]
    if ext_base != 1 or sys_start % 8 != 0:
        raise SystemExit("system start is not aligned")
    if log_b < ext_base + ext_size or p0_start != log_b + log_b_size:
        raise SystemExit("last logical is not past the extended entry")
    pkg = make_bootpkg(script, 0x4000, 0x4000, 0x2000)
    pkg_sectors = len(pkg) // 512
    fat_end = fat_start + fat_sectors
    boot_end = BOOT_SEC + pkg_sectors
    ext_end = ext_base + ext_size
    if not (ext_end > fat_end and ext_end > boot_end and fat_start > ext_base + 2):
        raise SystemExit("FAT or boot package is outside the extended entry")
    if boot_end > fat_start or fat_end > log_a:
        raise SystemExit("boot package meets the FAT partition")
    fat = build_fat16_window(None, fat_sectors, fat_sectors * 4, 2, "SCRIPT  BIN")
    mbr = mbr_bytes([
        (0x0B, p0_start, 1000000),
        (0x06, fat_start, fat_sectors),
        (0x05, ext_base, ext_size),
    ])
    big = os.path.join(outdir, "system-1g.ext4")
    subprocess.check_call([
        "mke2fs", "-q", "-F", "-t", "ext4", "-O", "^has_journal", "-L", "system",
        "-d", tree, big, "1G",
    ])
    if os.path.getsize(big) != 1073741824:
        raise SystemExit("1G ext4 is not the expected size")
    img = os.path.join(outdir, "emmc-user.img")
    chunks = [
        (0, mbr),
        (fat_start * 512, fat),
        (BOOT_SEC * 512, pkg),
    ]
    chunks.extend(chain_ebr_chunks(ext_base, logicals))
    write_at(img, image_sectors * 512, chunks)
    subprocess.check_call([
        "dd", "if=%s" % big, "of=%s" % img, "bs=4096",
        "seek=%d" % (sys_start * 512 // 4096),
        "conv=notrunc,sparse", "status=none",
    ])
    os.remove(big)
    with open(os.path.join(outdir, "mbr-expect.txt"), "w", encoding="ascii") as fh:
        fh.write("\n".join([
            "p1 %d %d 0b clamped" % (p0_start, tail),
            "p2 %d %d 06" % (fat_start, fat_sectors),
            "p3 %d %d 05" % (ext_base, ext_size),
            "p5 %d %d 83" % (log_a, log_a_size),
            "p6 %d %d 83" % (sys_start, sys_sectors),
            "p7 %d %d 83" % (log_b, log_b_size),
        ]) + "\n")
    with open(os.path.join(outdir, "layout.txt"), "w", encoding="ascii") as fh:
        fh.write("fat %d %d\n" % (fat_start, fat_sectors))
        fh.write("system %d %d\n" % (sys_start, sys_sectors))

    trunc = os.path.join(outdir, "trunc-system.img")
    with open(img, "rb") as src:
        # The superblock is the first 4 KiB of the placed filesystem.
        src.seek(sys_start * 512)
        head = src.read(65536)
    # Drop the logical that starts past this short file, and the primary
    # that follows it. The system logical still claims its full length.
    mbr_trunc = mbr_bytes([
        (0x06, fat_start, fat_sectors),
        (0x05, ext_base, ext_size),
    ])
    trunc_chunks = [
        (0, mbr_trunc),
        (fat_start * 512, fat),
        (BOOT_SEC * 512, pkg),
        (sys_start * 512, head),
    ]
    trunc_chunks.extend(chain_ebr_chunks(ext_base, logicals[:2]))
    write_at(trunc, sys_start * 512 + 65536, trunc_chunks)

    neg = os.path.join(outdir, "neg")
    os.makedirs(neg, exist_ok=True)
    boot_off = BOOT_SEC * 512
    full = pkg
    place_system_boot(
        os.path.join(neg, "bad-magic.img"), ext4, boot_off,
        make_bootpkg(script, 0x4000, 0x4000, 0x2000, magic=b"nope\x00\x00\x00\x00"),
        [], boot_off + 0x4000)
    place_system_boot(
        os.path.join(neg, "bad-sum.img"), ext4, boot_off,
        make_bootpkg(script, 0x4000, 0x4000, 0x2000, bad_sum=True),
        [], boot_off + 0x4000)
    place_system_boot(
        os.path.join(neg, "bad-uboot.img"), ext4, boot_off,
        make_bootpkg(script, 0x4000, 0x4000, 0x4000, script_bytes=b""),
        [], boot_off + 0x4000)
    place_system_boot(
        os.path.join(neg, "bad-script.img"), ext4, boot_off,
        make_bootpkg(script, 0x4000, 0x4000, 0x2000, script_bytes=b"\x00" * 16),
        [], boot_off + 0x4000)
    past_hdr = bytearray(512)
    past_hdr[0:48] = make_bootpkg(script, 0x1000, 0x8000, 0x2000)[:48]
    place_system_boot(
        os.path.join(neg, "past-eof.img"), ext4, boot_off, bytes(past_hdr),
        [], boot_off + 512)
    place_system_boot(
        os.path.join(neg, "overlap.img"), ext4, boot_off, full,
        [(0x06, BOOT_SEC, len(full) // 512)], boot_off + len(full))
    os.remove(small_ext4)
    print(outdir)


MARKER = b"PFMARK-NEXT-PART-BOUND"
POISON = "aic_userconfig_8800dc.txt"
POISON_PATH = "/vendor/modules/" + POISON


def debugfs_w(image, request):
    subprocess.check_call(
        ["debugfs", "-w", "-R", request, image],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def fs_params(data):
    if len(data) < 2048:
        raise SystemExit("fixture ext4 is short")
    magic = struct.unpack_from("<H", data, 1024 + 0x38)[0]
    if magic != 0xEF53:
        raise SystemExit("fixture ext4 magic")
    logb = struct.unpack_from("<I", data, 1024 + 0x18)[0]
    bsize = 1024 << logb
    blocks = struct.unpack_from("<I", data, 1024 + 4)[0]
    ipg = struct.unpack_from("<I", data, 1024 + 0x28)[0]
    isize = struct.unpack_from("<H", data, 1024 + 0x58)[0]
    if logb != 2 or bsize != 4096 or blocks != 1024 or ipg == 0 or isize < 128:
        raise SystemExit("fixture ext4 geometry")
    itable = struct.unpack_from("<I", data, bsize + 8)[0]
    return bsize, blocks, ipg, isize, itable


def inode_off(data, ino, bsize, ipg, isize, itable):
    group = (ino - 1) // ipg
    index = (ino - 1) % ipg
    if ino < 1 or group != 0:
        raise SystemExit("fixture inode group")
    off = itable * bsize + index * isize
    if off + isize > len(data):
        raise SystemExit("fixture inode offset")
    return off


def extent_leaf(data, off):
    magic, entries, _maxe, depth = struct.unpack_from("<HHHH", data, off + 0x28)
    if magic != 0xF30A or depth != 0 or entries < 1:
        raise SystemExit("fixture file extent")
    _logical, elen, hi, lo = struct.unpack_from("<IHHI", data, off + 0x28 + 12)
    return (lo | (hi << 32)), (elen & 0x7FFF)


def dir_lookup(data, ino, name, params):
    bsize, _blocks, ipg, isize, itable = params
    off = inode_off(data, ino, bsize, ipg, isize, itable)
    mode = struct.unpack_from("<H", data, off)[0]
    if (mode & 0o170000) != 0o040000:
        raise SystemExit("fixture path is not a directory")
    size = struct.unpack_from("<I", data, off + 4)[0]
    phys, elen = extent_leaf(data, off)
    if elen == 0 or phys * bsize + elen * bsize > len(data):
        raise SystemExit("fixture directory block")
    blob = data[phys * bsize:phys * bsize + min(size, elen * bsize)]
    pos = 0
    raw = name.encode("ascii")
    while pos + 8 <= len(blob):
        ent_ino, rec, name_len = struct.unpack_from("<IHB", blob, pos)
        if rec < 8 or pos + rec > len(blob):
            raise SystemExit("fixture directory entry")
        if ent_ino and name_len == len(raw) and blob[pos + 8:pos + 8 + name_len] == raw:
            return ent_ino
        pos += rec
    raise SystemExit("fixture path missing %s" % name)


def find_poison(data):
    params = fs_params(data)
    ino = 2
    for name in ("vendor", "modules", POISON):
        ino = dir_lookup(data, ino, name, params)
    bsize, _blocks, ipg, isize, itable = params
    return inode_off(data, ino, bsize, ipg, isize, itable), params


def wrap_system(path, fs_bytes, tail=b""):
    start = 64
    fs_sectors = len(fs_bytes) // 512
    end = start + fs_sectors
    parts = [(0x83, start, fs_sectors)]
    chunks = [(start * 512, fs_bytes)]
    if tail:
        if len(tail) % 512 != 0:
            raise SystemExit("fixture tail")
        parts.append((0x83, end, len(tail) // 512))
        chunks.append((end * 512, tail))
        end += len(tail) // 512
    chunks.insert(0, (0, mbr_bytes(parts)))
    write_at(path, end * 512, chunks)
    return start, fs_sectors


def write_sidecar(path, start, count):
    with open(path, "w", encoding="ascii") as fh:
        fh.write("%d %d\n" % (start, count))


def write_bytes(path, blob):
    with open(path, "wb") as fh:
        fh.write(blob)


def patch_copy(ext4):
    return bytearray(ext4)


def write_guard_fixtures(outdir, ext4):
    bad = os.path.join(outdir, "bad")
    os.makedirs(bad, exist_ok=True)
    params = fs_params(ext4)
    if params[0] != 4096 or params[1] != 1024:
        raise SystemExit("poison block is inside the filesystem")

    next_fs = os.path.join(bad, "extent-next.ext4")
    write_bytes(next_fs, ext4)
    debugfs_w(next_fs, "bmap %s 0 1024" % POISON_PATH)
    with open(next_fs, "rb") as fh:
        nxt = fh.read()
    off, _params = find_poison(nxt)
    phys, elen = extent_leaf(nxt, off)
    size = struct.unpack_from("<I", nxt, off + 4)[0]
    if phys != 1024 or elen != 1 or size != 64:
        raise SystemExit("poisoned extent did not stick")
    marker = (MARKER * (4096 // len(MARKER) + 1))[:4096]
    start, count = wrap_system(os.path.join(bad, "extent-next.img"), nxt, marker)
    write_sidecar(os.path.join(bad, "extent-next.txt"), start, count)
    write_bytes(os.path.join(bad, "next-part.marker"), marker)

    big_fs = os.path.join(bad, "extent-big.ext4")
    write_bytes(big_fs, ext4)
    debugfs_w(big_fs, "set_inode_field %s size 4194305" % POISON_PATH)
    with open(big_fs, "rb") as fh:
        big = fh.read()
    off, _params = find_poison(big)
    size = struct.unpack_from("<I", big, off + 4)[0]
    phys, elen = extent_leaf(big, off)
    if size != 4194305 or elen != 1 or phys >= 1024:
        raise SystemExit("oversized inode did not stick")
    start, count = wrap_system(os.path.join(bad, "extent-big.img"), big)
    write_sidecar(os.path.join(bad, "extent-big.txt"), start, count)

    link_fs = os.path.join(bad, "symlink.ext4")
    write_bytes(link_fs, ext4)
    debugfs_w(link_fs, "rm %s" % POISON_PATH)
    debugfs_w(link_fs, "symlink %s short-target" % POISON_PATH)
    with open(link_fs, "rb") as fh:
        link = fh.read()
    off, _params = find_poison(link)
    mode = struct.unpack_from("<H", link, off)[0]
    if (mode & 0o170000) != 0o120000:
        raise SystemExit("symlink inode did not stick")
    start, count = wrap_system(os.path.join(bad, "symlink.img"), link)
    write_sidecar(os.path.join(bad, "symlink.txt"), start, count)

    write_bytes(os.path.join(bad, "mbr-lba0.img"), mbr_image_sectors([(0x83, 0, 10)], 100))

    raw = patch_copy(ext4)
    off, _params = find_poison(raw)
    flags = struct.unpack_from("<I", raw, off + 0x20)[0]
    flags &= ~0x80000
    struct.pack_into("<I", raw, off + 0x20, flags)
    raw[off + 0x28:off + 0x28 + 60] = b"\x00" * 60
    struct.pack_into("<I", raw, off + 0x28, 1024)
    write_bytes(os.path.join(bad, "ext4-classic.img"), raw)

    raw = patch_copy(ext4)
    off, _params = find_poison(raw)
    flags = struct.unpack_from("<I", raw, off + 0x20)[0] | 0x10000000
    struct.pack_into("<I", raw, off + 0x20, flags)
    write_bytes(os.path.join(bad, "ext4-inline.img"), raw)

    raw = patch_copy(ext4)
    off, _params = find_poison(raw)
    struct.pack_into("<HHHH", raw, off + 0x28, 0xF30A, 1000, 1000, 0)
    write_bytes(os.path.join(bad, "ext4-entries.img"), raw)

    raw = patch_copy(ext4)
    off, params = find_poison(raw)
    bsize = params[0]
    phys, _elen = extent_leaf(bytes(raw), off)
    leaf = 201
    leaf_at = leaf * bsize
    raw[leaf_at:leaf_at + 64] = b"\x00" * 64
    struct.pack_into("<HHHH", raw, leaf_at, 0xF30A, 1, 4, 0)
    struct.pack_into("<IHHI", raw, leaf_at + 12, 0, 1, 0, phys)
    struct.pack_into("<HHHH", raw, off + 0x28, 0xF30A, 2, 4, 1)
    struct.pack_into("<IIHH", raw, off + 0x28 + 12, 0, leaf, 0, 0)
    struct.pack_into("<IIHH", raw, off + 0x28 + 24, 1, 1024, 0, 0)
    write_bytes(os.path.join(bad, "ext4-index.img"), raw)

    write_bytes(os.path.join(bad, "ext4-short.img"), b"\x00" * 100)
    bad_magic = bytearray(4096)
    struct.pack_into("<H", bad_magic, 1024 + 0x38, 0x1234)
    write_bytes(os.path.join(bad, "ext4-magic.img"), bad_magic)


def main(argv):
    if len(argv) == 3 and argv[1] == "--real":
        build_real(argv[2])
        return 0
    if len(argv) != 2:
        print("usage: make_fixture_emmc.py [--real] OUTDIR", file=sys.stderr)
        return 2
    build(argv[1])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
