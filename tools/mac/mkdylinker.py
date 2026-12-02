#!/usr/bin/env python3
"""Turn the PIE that ld64.lld links for c2o-dyld into a dyld file (Mac
track M2). ld64.lld can't write MH_DYLINKER files yet, so dyld is linked
as an MH_EXECUTE PIE with no libraries (-e __dyld_start, no __PAGEZERO, no
code signature), and this script then:
  - sets the file type to MH_DYLINKER (7), and
  - turns its LC_LOAD_DYLINKER ("/usr/lib/dyld") into LC_ID_DYLINKER,
  - empties its __PAGEZERO (vmsize 0: the kernel ignores empty segments).
    ld64.lld can't move __TEXT off address 0 without it (-image_base isn't
    implemented), and dyld must not reserve 4 GiB wherever it lands,
so the kernel's Mach-O parser knows it for a dyld (it refuses to run one
as a program) and a dyld never asks for a dyld. It refuses anything that
isn't exactly that shape. Our own code.

usage: mkdylinker.py IN OUT
"""
import struct
import sys

MH_MAGIC_64, MH_EXECUTE, MH_DYLINKER, MH_PIE = 0xFEEDFACF, 2, 7, 0x200000
LC_LOAD_DYLINKER, LC_ID_DYLINKER, LC_CODE_SIGNATURE, LC_SEGMENT_64 = 0xE, 0xF, 0x1D, 0x19
LIBRARY_CMDS = {0xC, 0x20, 0x80000018, 0x8000001F, 0x80000023}


def main(src, dst):
    b = bytearray(open(src, "rb").read())
    magic, cpu, sub, ftype, ncmds, sizeofcmds, flags = struct.unpack_from("<IIIIIII", b, 0)
    if magic != MH_MAGIC_64 or ftype != MH_EXECUTE or not flags & MH_PIE:
        sys.exit(f"{src}: not an MH_EXECUTE PIE")
    off, seen = 32, 0
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", b, off)
        if cmd in LIBRARY_CMDS:
            sys.exit(f"{src}: dyld may not load libraries (command 0x{cmd:x})")
        if cmd == LC_CODE_SIGNATURE:
            sys.exit(f"{src}: link with -no_adhoc_codesign (a signature would go stale)")
        if cmd == LC_SEGMENT_64 and bytes(b[off + 8:off + 24]).rstrip(b"\0") == b"__PAGEZERO":
            vmaddr, vmsize, fileoff, filesize, maxprot, initprot = struct.unpack_from("<QQQQII", b, off + 24)
            if vmaddr or filesize or maxprot or initprot:
                sys.exit(f"{src}: __PAGEZERO isn't a plain reservation")
            struct.pack_into("<Q", b, off + 32, 0)
        if cmd == LC_LOAD_DYLINKER:
            struct.pack_into("<I", b, off, LC_ID_DYLINKER)
            seen += 1
        off += size
    if off != 32 + sizeofcmds or seen != 1:
        sys.exit(f"{src}: expected one LC_LOAD_DYLINKER")
    struct.pack_into("<I", b, 12, MH_DYLINKER)
    open(dst, "wb").write(b)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
