#!/usr/bin/env python3
"""Damaged copies of a PE file for the W1 boot cases (each must be refused
by the kernel with ENOEXEC, never crash it). Our own code.

Usage: damage_pe.py IN OUT KIND
  trunc   the first 0x300 bytes only (the headers and sections cut off)
  wx      the first section made writable as well as executable
  x64     machine 0x8664 (x64, refused until the translator)
  reloc   a base relocation of an unknown type (and the image can't stay put)
"""
import struct
import sys


def main():
    src, dst, kind = sys.argv[1:4]
    b = bytearray(open(src, "rb").read())
    pe = struct.unpack_from("<I", b, 0x3C)[0]
    coff = pe + 4
    opt = coff + 20
    opt_size = struct.unpack_from("<H", b, coff + 16)[0]
    sect = opt + opt_size
    if kind == "trunc":
        b = b[:0x300]
    elif kind == "wx":
        flags = struct.unpack_from("<I", b, sect + 36)[0]
        struct.pack_into("<I", b, sect + 36, flags | 0x80000000 | 0x20000000)
    elif kind == "x64":
        struct.pack_into("<H", b, coff, 0x8664)
    elif kind == "reloc":
        # Directory 5 (base relocations): its first block's first entry gets type 3.
        rva, size = struct.unpack_from("<II", b, opt + 112 + 8 * 5)
        nsec = struct.unpack_from("<H", b, coff + 2)[0]
        for i in range(nsec):
            s = sect + 40 * i
            vsize, va, raw_size, raw_off = struct.unpack_from("<IIII", b, s + 8)
            if va <= rva < va + max(vsize, raw_size):
                at = raw_off + (rva - va) + 8
                ent = struct.unpack_from("<H", b, at)[0]
                struct.pack_into("<H", b, at, (3 << 12) | (ent & 0xFFF))
                break
        else:
            sys.exit("damage_pe: no relocation block")
        # Base far above the user range, so the image must move (and relocate).
        struct.pack_into("<Q", b, opt + 24, 0x7F0000000000)
    else:
        sys.exit(f"damage_pe: unknown kind {kind}")
    open(dst, "wb").write(bytes(b))


if __name__ == "__main__":
    main()
