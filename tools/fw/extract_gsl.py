#!/usr/bin/env python3
"""Reference reader for the Silead name table in an ELF32 LE ARM .ko.

The table starts at .data+4. Each entry is a name pointer, a pair count,
and a firmware pointer. Pointers are R_ARM_ABS32 relocations whose addend
is stored in the place. The selected firmware is the raw le32 pairs.
"""
import struct
import sys

ET_REL = 1
EM_ARM = 40
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_NOBITS = 8
SHT_REL = 9
R_ARM_ABS32 = 2
ENTRY = 12
DATA_SKIP = 4
MAX_ENTRIES = 256
MAX_PAIRS = 100000
NAME_MAX = 256


class GslError(Exception):
    pass


def u16(buf, off):
    if off < 0 or off + 2 > len(buf):
        raise GslError("bounds")
    return struct.unpack_from("<H", buf, off)[0]


def u32(buf, off):
    if off < 0 or off + 4 > len(buf):
        raise GslError("bounds")
    return struct.unpack_from("<I", buf, off)[0]


def load_secs(buf):
    if (len(buf) < 52 or buf[0:4] != b"\x7fELF" or buf[4] != 1
            or buf[5] != 1 or buf[6] != 1):
        raise GslError("not an ELF32 LE file")
    typ = u16(buf, 16)
    machine = u16(buf, 18)
    shoff = u32(buf, 32)
    ehsize = u16(buf, 40)
    shentsize = u16(buf, 46)
    shnum = u16(buf, 48)
    shstr = u16(buf, 50)
    if (typ != ET_REL or machine != EM_ARM or ehsize < 52 or shentsize < 40
            or shnum == 0 or shnum > 1024 or shstr >= shnum):
        raise GslError("unexpected ELF header")
    if shoff > len(buf) or shentsize * shnum > len(buf) - shoff:
        raise GslError("section headers out of range")
    secs = []
    for i in range(shnum):
        off = shoff + i * shentsize
        name = u32(buf, off)
        stype = u32(buf, off + 4)
        offset = u32(buf, off + 16)
        size = u32(buf, off + 20)
        link = u32(buf, off + 24)
        info = u32(buf, off + 28)
        entsize = u32(buf, off + 36)
        if stype != SHT_NOBITS:
            if offset + size < offset or offset + size > len(buf):
                raise GslError("section out of range")
        secs.append({
            "type": stype,
            "offset": offset,
            "size": size,
            "link": link,
            "entsize": entsize,
            "name": name,
        })
    return secs, shstr


def sec_name_eq(buf, shstr, name_off, want):
    if name_off >= shstr["size"]:
        raise GslError("section name")
    start = shstr["offset"] + name_off
    raw = want.encode("ascii")
    for i, byte in enumerate(raw):
        if (name_off + i >= shstr["size"] or start + i >= len(buf)
                or buf[start + i] != byte):
            return False
    end = name_off + len(raw)
    if end >= shstr["size"] or start + len(raw) >= len(buf) or buf[start + len(raw)] != 0:
        return False
    return True


def find_named(buf, secs, shstrndx, name):
    shstr = secs[shstrndx]
    for index, sec in enumerate(secs):
        if sec_name_eq(buf, shstr, sec["name"], name):
            return index
    raise GslError("missing section %s" % name)


def reloc_at(buf, rel, target):
    entsize = rel["entsize"] or 8
    if entsize < 8 or rel["size"] % entsize != 0:
        raise GslError("bad relocation section")
    hits = 0
    found = 0
    count = rel["size"] // entsize
    for i in range(count):
        off = rel["offset"] + i * entsize
        roff = u32(buf, off)
        rinfo = u32(buf, off + 4)
        if roff == target:
            hits += 1
            found = rinfo
    if hits > 1:
        raise GslError("duplicate relocation")
    if hits == 0:
        return None
    return found


def resolve_ptr(buf, secs, data, symtab, rinfo, place):
    sym = rinfo >> 8
    typ = rinfo & 0xFF
    if typ != R_ARM_ABS32:
        raise GslError("relocation is not R_ARM_ABS32")
    entsize = symtab["entsize"] or 16
    if (entsize < 16 or symtab["type"] != SHT_SYMTAB
            or symtab["size"] % entsize != 0):
        raise GslError("bad symbol table")
    nsyms = symtab["size"] // entsize
    if sym == 0 or sym >= nsyms:
        raise GslError("bad relocation index")
    soff = symtab["offset"] + sym * entsize
    value = u32(buf, soff + 4)
    shndx = u16(buf, soff + 14)
    if shndx == 0 or shndx >= len(secs) or shndx >= 0xFF00:
        raise GslError("bad symbol section")
    target = secs[shndx]
    if target["type"] == SHT_NOBITS:
        raise GslError("symbol has no file bytes")
    if place > data["size"] or data["size"] - place < 4:
        raise GslError("place")
    addend = u32(buf, data["offset"] + place)
    within = value + addend
    if within > target["size"]:
        raise GslError("resolved offset out of range")
    absolute = target["offset"] + within
    if absolute > len(buf):
        raise GslError("resolved offset out of range")
    return absolute, target["size"] - within


def read_cstr(buf, off, room):
    if off > len(buf) or room == 0:
        raise GslError("name is not a string")
    if room > len(buf) - off:
        room = len(buf) - off
    limit = room if room < NAME_MAX else NAME_MAX
    for i in range(limit):
        if buf[off + i] == 0:
            return buf[off:off + i].decode("ascii")
    raise GslError("name is not a string")


def entries(buf):
    secs, shstr = load_secs(buf)
    data_i = find_named(buf, secs, shstr, ".data")
    rel_i = find_named(buf, secs, shstr, ".rel.data")
    data = secs[data_i]
    rel = secs[rel_i]
    if data["type"] != SHT_PROGBITS or rel["type"] != SHT_REL:
        raise GslError("unexpected section type")
    if rel["link"] >= len(secs):
        raise GslError("bad symbol table link")
    if data["size"] < DATA_SKIP:
        raise GslError(".data is too small")
    symtab = secs[rel["link"]]
    found = []
    for i in range(MAX_ENTRIES):
        name_off = DATA_SKIP + i * ENTRY
        if name_off > data["size"] or data["size"] - name_off < ENTRY:
            if reloc_at(buf, rel, name_off) is not None:
                raise GslError("truncated name table")
            return found
        rinfo = reloc_at(buf, rel, name_off)
        if rinfo is None:
            return found
        name_file, name_room = resolve_ptr(buf, secs, data, symtab, rinfo, name_off)
        name = read_cstr(buf, name_file, name_room)
        n_pairs = u32(buf, data["offset"] + name_off + 4)
        if n_pairs > MAX_PAIRS:
            raise GslError("too many pairs")
        fw_info = reloc_at(buf, rel, name_off + 8)
        if fw_info is None:
            raise GslError("missing firmware relocation")
        fw_file, fw_room = resolve_ptr(buf, secs, data, symtab, fw_info, name_off + 8)
        nbytes = n_pairs * 8
        if nbytes > fw_room:
            raise GslError("firmware pairs out of range")
        found.append((name, bytes(buf[fw_file:fw_file + nbytes])))
    raise GslError("name table is too long")


def main(argv):
    if len(argv) == 3 and argv[2] == "--list":
        data = open(argv[1], "rb").read()
        for name, _blob in entries(data):
            print(name)
        return 0
    if len(argv) != 4:
        print("usage: extract_gsl.py KO VARIANT OUT", file=sys.stderr)
        return 2
    data = open(argv[1], "rb").read()
    picked = None
    for name, blob in entries(data):
        if picked is None and name == argv[2]:
            picked = blob
    if picked is None:
        print("variant not found", file=sys.stderr)
        return 1
    with open(argv[3], "wb") as out:
        out.write(picked)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except GslError as exc:
        print(str(exc), file=sys.stderr)
        sys.exit(1)
