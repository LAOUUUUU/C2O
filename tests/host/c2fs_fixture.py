#!/usr/bin/env python3
"""Make the c2fs volume tests/host/test_c2fs.c reads, and its manifest
(disk lane D4). Our own code. Built in code with tools/c2fs.py's writer,
not from a folder: a Mac's folder can't hold two names that differ only in
case, nor a 4 GiB file cheaply.

    c2fs_fixture.py OUT.img OUT.manifest
    c2fs_fixture.py small OUT.img
    c2fs_fixture.py layouts OUT.txt   the layout of ~400 sizes, for the C side to match

Manifest lines (UTF-8, space-separated, paths from the root):
    f PATH SIZE CRC     a file: its size and the CRC-32C of its bytes (hex)
    z PATH SIZE         a sparse file: its size (its contents in b lines)
    b PATH OFF LEN CRC  LEN bytes of the file at OFF have this CRC-32C
    d PATH ENTRIES      a directory and how many entries it has
    l PATH TARGET       a link
    L DIR QUERY NAME    looking QUERY up in DIR finds the entry stored as NAME
    N DIR QUERY         looking QUERY up in DIR finds nothing"""
import os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import c2fs  # noqa: E402
from c2fs import Node, T_FILE, T_DIR, T_LINK, F_FOLD, crc32c  # noqa: E402

T0 = 1764720000 * 10**9                            # a fixed time, so the image is the same every build


def f(data, mode=0o644):
    return Node(T_FILE, mode=mode, times=(T0, T0 + 1, T0 + 2, T0 + 3), data=data)


def d(**kw):
    return Node(T_DIR, mode=0o755, times=(T0, T0, T0, T0), **kw)


def pattern(n, seed):
    return bytes((i * 31 + seed + (i >> 12)) & 0xFF for i in range(n))


def small(out_img):
    """A small volume for the damage and fuzz tests: a directory of several
    leaves, a file with an extent tree, both kinds of link."""
    root = d()
    root.children[b"hello.txt"] = f(b"hello from c2fs\n")
    many = d()
    for k in range(400):
        many.children[b"name-%03d" % k] = f(pattern(k % 50, k))
    root.children[b"dir"] = many
    pieces = Node(T_FILE, mode=0o600, times=(T0, T0, T0, T0))
    pieces.chunks = {2 * k: pattern(4096, k) for k in range(40)}
    root.children[b"pieces.bin"] = pieces
    root.children[b"short-link"] = Node(T_LINK, target=b"hello.txt", times=(T0, T0, T0, T0))
    root.children[b"long-link"] = Node(T_LINK, target=b"y/" * 100 + b"end", times=(T0, T0, T0, T0))
    fold = d(flags=F_FOLD)
    fold.children[b"ReadMe.TXT"] = f(b"read me\n")
    root.children[b"folding"] = fold
    size = 8 * 1024 * 1024
    with open(out_img, "wb") as fh:
        fh.truncate(size)
    with open(out_img, "r+b") as fh:
        c2fs.mkfs_tree(fh, 0, size // 4096, root, label=b"small", seed=5, now_ns=T0)


def layouts(out):
    """Sizes where the layout changes shape: the smallest volumes, a last
    group just big enough or one block short, the descriptor table growing
    a block (64 groups), and the largest. One line each: L and the layout,
    or L and "none"."""
    sizes = set(range(500, 530)) | {2048, 4096, 300000, 2097152, 2105412, 2097552, 1 << 44, (1 << 44) + 1}
    for G in (1, 2, 3):
        for groups in (1, 2, 63, 64, 65, 127, 128, 129):
            for extra in (0, 1, 2):
                for jl in (256, 8192):                   # the journal's length depends on L: try both
                    g0 = 2 + G + jl
                    for T in (8, 512, 2048):
                        for d in (-1, 0, 1):
                            sizes.add(g0 + (groups - 1) * 32768 + 2 + T + extra + d + 1)
                            sizes.add(g0 + groups * 32768 + d + 1)
    with open(out, "w") as fh:
        for L in sorted(x for x in sizes if x > 0):
            try:
                if L < 512:
                    raise ValueError
                lay = c2fs.Layout(L)
            except (ValueError, SystemExit):
                fh.write(f"{L} none\n")
                continue
            fh.write(f"{L} {lay.jlen} {lay.G} {lay.group0} {lay.bpg} {lay.groups} {lay.ipg} {lay.itable}\n")


def main():
    if sys.argv[1] == "small":
        return small(sys.argv[2])
    if sys.argv[1] == "layouts":
        return layouts(sys.argv[2])
    out_img, out_man = sys.argv[1], sys.argv[2]
    man = []
    root = d()
    root.children[b"hello.txt"] = f(b"hello from c2fs\n")
    root.children[b"a"] = f(b"lower\n")
    root.children[b"A"] = f(b"UPPER!\n")
    long = b"L" * 251 + b".txt"
    root.children[long] = f(b"a 255-byte name\n")
    root.children["café.txt".encode()] = f(b"cafe\n")
    root.children["😀".encode()] = f(b"smile\n")
    root.children[b"exact.bin"] = f(pattern(3 * 4096, 7))
    root.children[b"odd.bin"] = f(pattern(10000, 9))
    # A file in 2,000 pieces: data blocks with holes between them (an extent tree two levels deep).
    many = Node(T_FILE, mode=0o600, times=(T0, T0, T0, T0))
    many.chunks = {2 * k: pattern(4096, k) for k in range(2000)}
    root.children[b"pieces.bin"] = many
    # 4 GiB and 3 bytes, data only at the start and at the very end.
    sparse = Node(T_FILE, mode=0o644, times=(T0, T0, T0, T0))
    big = 4 * 1024 ** 3 + 3
    sparse.chunks = {0: pattern(4096, 1), big // 4096: pattern(big % 4096, 2)}
    root.children[b"sparse.bin"] = sparse
    root.children[b"short-link"] = Node(T_LINK, target=b"hello.txt", times=(T0, T0, T0, T0))
    root.children[b"long-link"] = Node(T_LINK, target=b"x/" * 150 + b"end", times=(T0, T0, T0, T0))
    root.children[b"empty"] = d()
    hk = d()
    for k in range(100000):
        hk.children[b"f%05d" % k] = f(b"")
    root.children[b"many"] = hk
    fold = d(flags=F_FOLD)
    fold.children[b"ReadMe.TXT"] = f(b"read me\n")
    fold.children["Straße".encode()] = f(b"street\n")
    sub = d()
    sub.children[b"Inner"] = f(b"inner\n")
    fold.children[b"Sub"] = sub
    root.children[b"folding"] = fold

    size = 2 * 1024 ** 3                           # sparse; room for 100,000 inodes at one per 16 KiB
    with open(out_img, "wb") as fh:
        fh.truncate(size)
    with open(out_img, "r+b") as fh:
        c2fs.mkfs_tree(fh, 0, size // 4096, root, label=b"fixture", seed=4, now_ns=T0)

    def file_line(path, node):
        if node.chunks is not None:
            # A file built from pieces: its size, then each piece and a few
            # points in the holes as ranges (b lines), not a CRC of every byte.
            size = max(lb * 4096 + len(c) for lb, c in node.chunks.items())
            man.append(f"z {path} {size}")
            items = sorted(node.chunks.items())
            for lb, c in items[:3] + items[-3:]:
                man.append(f"b {path} {lb * 4096} {len(c)} {crc32c(c):08x}")
            for lb, c in items[:2]:
                if lb + 1 not in node.chunks and (lb + 1) * 4096 < size:
                    man.append(f"b {path} {(lb + 1) * 4096} 4096 {crc32c(bytes(4096)):08x}")
            mid = (size // 2) // 4096 * 4096
            if mid // 4096 not in node.chunks:
                man.append(f"b {path} {mid} 4096 {crc32c(bytes(4096)):08x}")
        else:
            man.append(f"f {path} {len(node.data)} {crc32c(node.data):08x}")

    def walk(path, node):
        man.append(f"d {path or '/'} {len(node.children)}")
        for name, c in node.children.items():
            p = path + "/" + name.decode()
            if c.kind == T_DIR:
                if name != b"many":
                    walk(p, c)
                else:
                    man.append(f"d {p} {len(c.children)}")
            elif c.kind == T_FILE:
                if node is not hk:
                    file_line(p, c)
            else:
                man.append(f"l {p} {c.target.decode()}")
    walk("", root)
    man += ["f /many/f00000 0 00000000", "f /many/f99999 0 00000000", "f /many/f54321 0 00000000",
            "N / readme.txt", "N / B", "L / a a", "L / A A", "N /many f100000",
            "L /folding readme.txt ReadMe.TXT", "L /folding README.TXT ReadMe.TXT", "L /folding STRAßE Straße",
            "L /folding straße Straße", "N /folding STRASSE", "N /folding STRAẞE", "L /folding sub Sub",
            "L /folding/Sub INNER Inner", "N /folding/Sub inner2"]
    # The rule is simple uppercase per UTF-16 unit (decision 024): ß has no
    # simple uppercase, so "STRASSE" is another name, and so is "STRAẞE"
    # (U+1E9E, which folds to itself).
    with open(out_man, "w", encoding="utf-8") as m:
        m.write("\n".join(man) + "\n")


if __name__ == "__main__":
    main()
