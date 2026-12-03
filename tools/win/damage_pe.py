#!/usr/bin/env python3
"""Damaged copies of a PE file for the W1 boot cases (each must be refused
by the kernel with ENOEXEC, never crash it). Our own code.

Usage: damage_pe.py IN OUT KIND
  trunc   the first 0x300 bytes only (the headers and sections cut off)
  wx      the first section made writable as well as executable
  x64     machine 0x8664 (x64, refused until the translator)
  reloc   a base relocation of an unknown type (and the image can't stay put)
  dll     its import names a DLL other than ntdll (W1 binds ntdll only)
  sym     one imported name changed to a symbol ntdll doesn't export
  noreloc the base relocation directory emptied (use a program that has
          absolute pointers and must move: it must not run unrelocated)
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
        # Base 0, below the lowest user address, so the image must move (and relocate).
        struct.pack_into("<Q", b, opt + 24, 0)
    elif kind == "noreloc":
        # The relocation directory emptied and DYNAMIC_BASE cleared: an image
        # that says it can't move, linked where it can't stay.
        struct.pack_into("<II", b, opt + 112 + 8 * 5, 0, 0)
        dllchar = struct.unpack_from("<H", b, opt + 70)[0]
        struct.pack_into("<H", b, opt + 70, dllchar & ~0x40)
    elif kind in ("dll", "sym"):
        # The names are plain ASCII in .rdata: change one, same length.
        old, new = (b"ntdll.dll\0", b"ntxyz.dll\0") if kind == "dll" else (b"NtWriteFile\0", b"NtWriteFilx\0")
        at = b.find(old)
        if at < 0 or b.find(old, at + 1) >= 0:
            sys.exit(f"damage_pe: {old!r} not found exactly once")
        b[at:at + len(new)] = new
    else:
        sys.exit(f"damage_pe: unknown kind {kind}")
    open(dst, "wb").write(bytes(b))


if __name__ == "__main__":
    main()
