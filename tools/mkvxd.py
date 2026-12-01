#!/usr/bin/env python3
"""
mkvxd.py - link an i386 COFF object (clang -target i686-pc-windows-msvc) into a
Windows 9x dynamically loadable VxD (LE format).

The layout mirrors a known-good dynamic VxD (WinPcap 3.1's npf.vxd):
one 32-bit object (code + data), 512-byte pages, internal 32-bit offset
fixups, entry ordinal 1 = <NAME>_DDB, module flags 0x38000, DDK 4.0.

usage: mkvxd.py input.obj output.vxd NAME "description"
"""
import struct
import sys

PAGE = 0x200
OBJ_FLAGS = 0x2045          # readable | executable | preloaded | 32-bit (as npf.vxd)


def read_coff(path):
    d = open(path, "rb").read()
    machine, nsec, _, symptr, nsym, osz, _ = struct.unpack_from("<HHIIIHH", d, 0)
    assert machine == 0x14C, "need an i386 COFF object"
    strtab = symptr + 18 * nsym
    secs = []
    for i in range(nsec):
        o = 20 + osz + 40 * i
        name = d[o:o + 8].rstrip(b"\0")
        if name.startswith(b"/"):
            off = int(name[1:])
            name = d[strtab + off:d.index(b"\0", strtab + off)]
        size, ptr, rptr, _, nrel, _, ch = struct.unpack_from("<IIIIHHI", d, o + 16)
        relocs = [struct.unpack_from("<IIH", d, rptr + 10 * k) for k in range(nrel)]
        al = (ch >> 20) & 0xF
        secs.append(dict(name=name.decode(), size=size, data=d[ptr:ptr + size] if ptr else bytes(size),
                         relocs=relocs, ch=ch, align=(1 << (al - 1)) if al else 16))
    syms, i = [], 0
    while i < nsym:
        o = symptr + 18 * i
        if struct.unpack_from("<I", d, o)[0] == 0:
            off = struct.unpack_from("<I", d, o + 4)[0]
            name = d[strtab + off:d.index(b"\0", strtab + off)].decode()
        else:
            name = d[o:o + 8].rstrip(b"\0").decode()
        value, secnum, _, scl, naux = struct.unpack_from("<IhHBB", d, o + 8)
        syms.append(dict(name=name, value=value, sec=secnum, scl=scl))
        syms.extend([None] * naux)
        i += 1 + naux
    return secs, syms


def link(objpath):
    secs, syms = read_coff(objpath)
    keep = [i for i, s in enumerate(secs)
            if not (s["ch"] & 0x800) and not s["name"].startswith((".debug", ".llvm"))]
    # code first, then read-only data, data, bss
    rank = lambda s: 0 if s["ch"] & 0x20 else 2 if s["ch"] & 0x80 else 1
    keep.sort(key=lambda i: (rank(secs[i]), i))
    image = bytearray()
    base = {}
    for i in keep:
        s = secs[i]
        image += bytes((-len(image)) % max(s["align"], 4))
        base[i + 1] = len(image)
        image += s["data"]

    def sym_off(idx):
        s = syms[idx]
        if s["sec"] <= 0 or s["sec"] not in base:
            raise SystemExit("unresolved or unsupported symbol: %s" % s["name"])
        return base[s["sec"]] + s["value"]

    fixups = []                     # (source offset, target offset)
    for i in keep:
        for off, symidx, typ in secs[i]["relocs"]:
            p = base[i + 1] + off
            tgt = sym_off(symidx)
            if typ == 0x06:         # DIR32: absolute -> loader fixup
                tgt += struct.unpack_from("<I", image, p)[0]
                struct.pack_into("<I", image, p, tgt)
                fixups.append((p, tgt))
            elif typ == 0x14:       # REL32: position independent within the object
                v = struct.unpack_from("<i", image, p)[0] + tgt - (p + 4)
                struct.pack_into("<i", image, p, v)
            else:
                raise SystemExit("unsupported relocation type %#x" % typ)
    syms_by_name = {s["name"]: k for k, s in enumerate(syms) if s}
    return image, fixups, syms_by_name, sym_off


def build_le(image, fixups, ddb_off, name, desc):
    npages = (len(image) + PAGE - 1) // PAGE
    image = image + bytes(npages * PAGE - len(image))
    last = len(image) - (npages - 1) * PAGE if npages else 0
    last = (len(image.rstrip(b"\0")) - (npages - 1) * PAGE) or PAGE
    if last <= 0:
        last = PAGE

    # fixup records per page (a 4-byte fixup crossing a page goes into both pages)
    per_page = [[] for _ in range(npages)]
    for src, tgt in sorted(fixups):
        for pg in {src // PAGE, (src + 3) // PAGE}:
            if pg < npages:
                per_page[pg].append((src - pg * PAGE, tgt))
    fixrec = bytearray()
    fixpage = []
    for recs in per_page:
        fixpage.append(len(fixrec))
        for srcoff, tgt in recs:
            if tgt > 0xFFFF:
                fixrec += struct.pack("<BBhBI", 0x07, 0x10, srcoff, 1, tgt)
            else:
                fixrec += struct.pack("<BBhBH", 0x07, 0x00, srcoff, 1, tgt)
    fixpage.append(len(fixrec))

    nb = name.encode()
    resnames = bytes([len(nb)]) + nb + struct.pack("<H", 0) + b"\0"
    entry = struct.pack("<BBH", 1, 3, 1) + struct.pack("<BI", 3, ddb_off) + b"\0"
    ddbname = nb + b"_DDB"
    db = desc.encode()[:127]
    nonres = bytes([len(db)]) + db + struct.pack("<H", 0) + bytes([len(ddbname)]) + ddbname + \
        struct.pack("<H", 1) + b"\0"

    LE_OFF = 0x80
    HDR = 0xC4
    objtab = HDR
    pagemap = objtab + 24
    resname = pagemap + 4 * npages
    entry_off = resname + len(resnames)
    fixpage_off = entry_off + len(entry)
    fixrec_off = fixpage_off + 4 * (npages + 1)
    impmod_off = fixrec_off + len(fixrec)
    end_loader = impmod_off
    data_pages = (LE_OFF + end_loader + PAGE - 1) // PAGE * PAGE
    nonres_off = data_pages + len(image)

    hdr = bytearray(HDR)
    struct.pack_into("<2sBBIHHII", hdr, 0, b"LE", 0, 0, 0, 2, 4, 0, 0x38000)
    vals = [npages, 0, 0, 0, 0, PAGE, last, impmod_off - fixpage_off, 0, fixpage_off - objtab, 0,
            objtab, 1, pagemap, 0, 0, 0, resname, entry_off, 0, 0, fixpage_off, fixrec_off,
            impmod_off, 0, impmod_off, 0, data_pages, npages, nonres_off, len(nonres), 0, 0, 0, 0, 0, 0, 0]
    struct.pack_into("<" + "I" * len(vals), hdr, 0x14, *vals)
    struct.pack_into("<H", hdr, 0xC2, 0x0400)       # DDK version (as npf.vxd)

    objent = struct.pack("<IIIIII", len(image.rstrip(b"\0")) if False else len(image), 0, OBJ_FLAGS, 1, npages, 0)
    pmap = b"".join(struct.pack(">I", (p + 1) << 8) for p in range(npages))
    loader = bytes(hdr) + objent + pmap + resnames + entry + \
        b"".join(struct.pack("<I", x) for x in fixpage) + bytes(fixrec)
    assert len(loader) == end_loader

    mz = bytearray(0x40)
    struct.pack_into("<2sHHHHHHHHHHHHH", mz, 0, b"MZ", 0x80, 1, 0, 4, 0, 0xFFFF, 0, 0xB8, 0, 0, 0, 0x40, 0)
    struct.pack_into("<I", mz, 0x3C, LE_OFF)
    stub = bytes.fromhex("0e1fba0e00b409cd21b8014ccd21") + b"Win98 VxD - not a DOS program.\r\n$"
    out = bytes(mz) + stub
    out += bytes(LE_OFF - len(out)) + loader
    out += bytes(data_pages - len(out)) + bytes(image) + nonres
    return out, npages, len(fixups)


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    objpath, outpath, name, desc = sys.argv[1:]
    image, fixups, by_name, sym_off = link(objpath)
    ddb = "_%s_DDB" % name
    if ddb not in by_name:
        sys.exit("DDB symbol %s not found" % ddb)
    ddb_off = sym_off(by_name[ddb])
    data, npages, nfix = build_le(image, fixups, ddb_off, name, desc)
    open(outpath, "wb").write(data)
    print("wrote %s: %d bytes, %d pages, %d fixups, DDB at %#x" % (outpath, len(data), npages, nfix, ddb_off))


if __name__ == "__main__":
    main()
