#!/usr/bin/env python3
"""Make or read a C2O disk image (disk lane D2, decision 027). Our own code.

A raw image with a GPT: a protective MBR, the header at LBA 1 and its
backup at the last LBA, 128 entries of 128 bytes before each, CRC-32 over
both (zlib's). Partitions start on 1 MiB boundaries. Written independently
of the kernel's reader (kernel/blk/gpt.c), so each checks the other; macOS
reads these images too (`hdiutil attach -nomount` + `diskutil list`).

    tools/mkdisk.py OUT --size 4G                      the C2O layout (below)
    tools/mkdisk.py OUT --size 64M --layout test       small, for tests
    tools/mkdisk.py OUT --size 1G --part data:c2o-data:rest
    tools/mkdisk.py --list IMG                         print an image's table

Layouts (system-services plan 3.1):
    c2o   c2o-bootctl 64K, c2o-sys-a 1G, c2o-sys-b 1G, c2o-data (the rest)
    test  c2o-bootctl 64K, c2o-sys-a 8M, c2o-sys-b 8M, c2o-data 16M, c2o-xfer (the rest)
Types: c2o-bootctl, c2o-sys, c2o-data, basic-data (also c2o-xfer, which
the Mac mounts), efi-system, or a GUID; "empty" leaves the slot unused. --seed N makes the GUIDs
repeatable (tests). The image is sparse: only the tables take space."""
import argparse, os, random, struct, sys, uuid, zlib

TYPES = {
    "c2o-bootctl": "F359ADB1-9FAC-4743-9815-453774FE5426",
    "c2o-sys": "A045FE7E-6317-45DC-A8CC-B9427C4F83B8",
    "c2o-data": "11D6E0B3-CBDD-4C7D-B5B4-703C578CD5D8",
    "basic-data": "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7",
    "efi-system": "C12A7328-F81F-11D2-BA4B-00A0C93EC93B",
}
LAYOUTS = {
    "c2o": [("c2o-bootctl", "c2o-bootctl", "64K"), ("c2o-sys-a", "c2o-sys", "1G"),
            ("c2o-sys-b", "c2o-sys", "1G"), ("c2o-data", "c2o-data", "rest")],
    "test": [("c2o-bootctl", "c2o-bootctl", "64K"), ("c2o-sys-a", "c2o-sys", "8M"), ("c2o-sys-b", "c2o-sys", "8M"),
             ("c2o-data", "c2o-data", "16M"), ("c2o-xfer", "basic-data", "rest")],
}
NENT, ESIZE = 128, 128                     # 16 KiB of entries, the usual


def size(text):
    units = {"K": 1 << 10, "M": 1 << 20, "G": 1 << 30, "T": 1 << 40}
    t = text.strip().upper()
    try:
        if t[-1:] in units:
            return int(float(t[:-1]) * units[t[-1]])
        return int(t)
    except ValueError:
        sys.exit(f"mkdisk: not a size: {text!r}")


def guid_bytes(text):
    """A GUID's text → 16 bytes as GPT stores them (the first three fields little-endian)."""
    return uuid.UUID(text).bytes_le


def guid_text(b):
    return str(uuid.UUID(bytes_le=bytes(b))).upper()


def type_guid(name):
    if name == "c2o-xfer":
        name = "basic-data"
    if name in TYPES:
        return guid_bytes(TYPES[name])
    try:
        return guid_bytes(name)
    except ValueError:
        sys.exit(f"mkdisk: unknown partition type {name!r}")


def header(bs, my, alt, first_usable, last_usable, disk_guid, entries_lba, array_crc):
    h = bytearray(92)
    struct.pack_into("<8sIII4xQQQQ16sQIII", h, 0, b"EFI PART", 0x00010000, 92, 0, my, alt, first_usable,
                     last_usable, disk_guid, entries_lba, NENT, ESIZE, array_crc)
    struct.pack_into("<I", h, 16, zlib.crc32(bytes(h)))
    return bytes(h) + bytes(bs - 92)


def make(path, total, parts, rnd, bs=512):
    if total % bs:
        sys.exit(f"mkdisk: the size must be a whole number of {bs}-byte blocks")
    array_blocks = NENT * ESIZE // bs          # 32 at 512 bytes, 4 at 4096
    align = (1 << 20) // bs                    # 1 MiB in blocks
    nblocks = total // bs
    last = nblocks - 1
    first_usable, last_usable = 2 + array_blocks, last - array_blocks - 1
    if nblocks < 2 * align + 2 * array_blocks:
        sys.exit("mkdisk: the image is too small")
    entries = bytearray(NENT * ESIZE)
    at = align
    for i, (name, ptype, psize) in enumerate(parts):
        if i >= NENT:
            sys.exit("mkdisk: too many partitions")
        if ptype == "empty":                   # leave this slot unused (tests)
            continue
        if psize == "rest":
            if i + 1 != len(parts):
                sys.exit("mkdisk: only the last partition can take the rest")
            end = last_usable
        else:
            n = (size(psize) + bs - 1) // bs
            end = at + n - 1
        if end > last_usable or end < at:
            sys.exit(f"mkdisk: partition {name} doesn't fit")
        n16 = name.encode("utf-16-le")
        if len(n16) > 72:
            sys.exit(f"mkdisk: partition name {name!r} is longer than 36 UTF-16 units")
        e = struct.pack("<16s16sQQQ72s", type_guid(ptype), rnd(16), at, end, 0, n16)
        entries[i * ESIZE:i * ESIZE + len(e)] = e
        at = (end + 1 + align - 1) // align * align
    array_crc = zlib.crc32(bytes(entries))
    disk_guid = rnd(16)
    mbr = bytearray(bs)
    # One record: not bootable, CHS start 0/0/2, type 0xEE, CHS end all
    # ones, LBA 1, the rest of the disk (capped at 32 bits).
    struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, min(last, 0xFFFFFFFF))
    mbr[510:512] = b"\x55\xaa"
    with open(path, "wb") as f:
        f.truncate(total)                  # sparse: only the tables are written
        f.seek(0)
        f.write(mbr)
        f.write(header(bs, 1, last, first_usable, last_usable, disk_guid, 2, array_crc))
        f.seek(2 * bs)
        f.write(entries)
        f.seek((last - array_blocks) * bs)
        f.write(entries)
        f.write(header(bs, last, 1, first_usable, last_usable, disk_guid, last - array_blocks, array_crc))


def read_table(path, bs=512):
    """Both copies checked (an independent reader, for tests and --list)."""
    if not os.path.isfile(path):
        sys.exit(f"mkdisk: {path}: no such image")
    nblocks = os.path.getsize(path) // bs
    if nblocks < 6:
        sys.exit(f"mkdisk: {path}: too small for a GPT")
    out = []
    with open(path, "rb") as data:
        def block(lba, n=1):
            data.seek(lba * bs)
            return data.read(n * bs)

        for lba in (1, nblocks - 1):
            blk = block(lba)
            sig, rev, hs, crc, my, alt, fu, lu, dg, ent, n, es, acrc = struct.unpack("<8sIII4xQQQQ16sQIII", blk[:92])
            ok = sig == b"EFI PART" and 92 <= hs <= bs and my == lba and 0 < n * es <= 1 << 20
            if ok:
                h = blk[:hs]
                ok = zlib.crc32(h[:16] + b"\0\0\0\0" + h[20:]) == crc
            arr = block(ent, (n * es + bs - 1) // bs)[:n * es] if ok else b""
            ok = ok and zlib.crc32(arr) == acrc
            out.append((ok, fu, lu, dg, arr, es, n))
    good = next((t for t in out if t[0]), None)
    if not good:
        sys.exit(f"mkdisk: {path}: no valid GPT")
    _, fu, lu, dg, arr, es, n = good
    parts = []
    for i in range(n):
        e = arr[i * es:i * es + 128]
        t, u, first, lastb, attrs, name = struct.unpack("<16s16sQQQ72s", e)
        if t == bytes(16):
            continue
        parts.append((i + 1, guid_text(t), first, lastb, name.decode("utf-16-le").split("\0")[0]))
    return [o[0] for o in out], guid_text(dg), fu, lu, parts


def main():
    ap = argparse.ArgumentParser(description="Make or read a C2O disk image with a GPT.")
    ap.add_argument("out", nargs="?", help="the image to make")
    ap.add_argument("--size", help="image size, e.g. 4G")
    ap.add_argument("--layout", choices=sorted(LAYOUTS), help="a partition layout")
    ap.add_argument("--part", action="append", default=[], help="NAME:TYPE:SIZE (SIZE may be 'rest'), repeatable")
    ap.add_argument("--seed", type=int, help="repeatable GUIDs")
    ap.add_argument("--block", type=int, choices=(512, 4096), default=512, help="logical block size (QEMU: logical_block_size)")
    ap.add_argument("--list", metavar="IMG", help="print an image's partition table")
    a = ap.parse_args()
    if a.list:
        oks, dg, fu, lu, parts = read_table(a.list, a.block)
        names = {v: k for k, v in TYPES.items()}
        print(f"{a.list}: disk {dg}, usable LBA {fu}-{lu}, primary {'ok' if oks[0] else 'BAD'}, "
              f"backup {'ok' if oks[1] else 'BAD'}")
        for slot, t, first, last, name in parts:
            mib = (last - first + 1) * a.block / (1 << 20)
            print(f"  p{slot}: {name or '-':12} {names.get(t, t):12} LBA {first}-{last} ({mib:g} MiB)")
        return
    if not a.out or not a.size:
        ap.error("an image path and --size are needed")
    parts = list(LAYOUTS[a.layout]) if a.layout else []
    for p in a.part:
        bits = p.split(":")
        if len(bits) != 3:
            ap.error(f"--part {p}: NAME:TYPE:SIZE")
        parts.append(tuple(bits))
    if not parts:
        parts = list(LAYOUTS["c2o"])
    r = random.Random(a.seed) if a.seed is not None else None
    rnd = (lambda n: bytes(r.getrandbits(8) for _ in range(n))) if r else os.urandom
    make(a.out, size(a.size), parts, rnd, a.block)


if __name__ == "__main__":
    main()
