#!/usr/bin/env python3
"""Make, read and check c2fs volumes on the host (disk lane D4, decision 027).
Our own code, written from docs/modules/c2fs-format.md alone (the kernel's
reader is written from the same page: each checks the other).

    tools/c2fs.py mkfs IMG [--part N] --from DIR [--fold] [--label L] [--seed S] [--size 64M]
    tools/c2fs.py ls IMG [--part N] [PATH]
    tools/c2fs.py get IMG [--part N] PATH OUT
    tools/c2fs.py info IMG [--part N]
    tools/c2fs.py fsck IMG [--part N]

IMG is a raw image; --part N uses GPT partition N of it (tools/mkdisk.py),
without it the whole image is the volume. mkfs makes the image (of --size)
if it doesn't exist. Files are copied with their modes and times (owners
become 0 unless --keep-owners), all-zero 4 KiB blocks become holes, links
are kept as links; anything else (sockets, devices) is skipped with a
warning. --fold makes the root fold names (and so every directory under it).
Tests build trees in code (mkfs_tree) instead of from a folder, since a
Mac's folder can't hold two names that differ only in case.

Writing into a volume that exists (put) comes with D5."""
import argparse, hashlib, os, random, re, stat, struct, sys, time, uuid

BS = 4096
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

SB_MAGIC, IN_MAGIC, EXTN_MAGIC, DIRN_MAGIC, EX_MAGIC = 0x53463243, 0x4E493243, 0x4E545845, 0x4E524944, 0x5845
T_FILE, T_DIR, T_LINK = 1, 2, 6
F_APPEND, F_IMMUTABLE, F_FOLD, F_INLINE = 0x100, 0x200, 0x1000, 0x2000
INCOMPAT_JOURNAL = 1
INCOMPAT_RECOVER = 2                               # mounted read-write (or crashed): the journal may hold transactions
JD_MAGIC, JC_MAGIC = 0x444A3243, 0x434A3243         # journal descriptor ("C2JD") and commit ("C2JC") blocks
JD_TAGS = 508
ROOT_INO = 2
EXT_LEAF_MAX, EXT_INDEX_MAX, ROOT_EXT_MAX, ROOT_INDEX_MAX = 169, 254, 6, 9
DIR_INTERNAL_MAX = 169
INLINE_MAX = 152


# ---- CRC-32C (Castagnoli) ----
def _crc_table():
    t = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0x82F63B78 if c & 1 else c >> 1
        t.append(c)
    return t


_CT = _crc_table()


def crc32c(data, crc=0):
    c = crc ^ 0xFFFFFFFF
    for b in data:
        c = (c >> 8) ^ _CT[(c ^ b) & 0xFF]
    return c ^ 0xFFFFFFFF


def obj_crc(vol_uuid, number, data, field):
    """The format's checksum: over the UUID, the object's number, its bytes with field zeroed."""
    z = bytes(data[:field]) + b"\0\0\0\0" + bytes(data[field + 4:])
    return crc32c(z, crc32c(struct.pack("<Q", number), crc32c(vol_uuid)))


# ---- names ----
_FOLD = None


def _fold_table():
    global _FOLD
    if _FOLD is None:
        text = open(os.path.join(ROOT, "kernel", "lib", "fold_table.h")).read()
        _FOLD = {int(a, 16): int(b, 16) for a, b in re.findall(r"\{0x([0-9a-f]+),0x([0-9a-f]+)\}", text)}
    return _FOLD


def fold_name(name):
    """Decision 024's rule: every code point below U+10000 (one UTF-16
    unit, lone surrogates too) through the frozen table; nothing else changes."""
    t = _fold_table()
    try:
        s = name.decode("utf-8", "surrogatepass")
    except UnicodeDecodeError:
        raise ValueError("not WTF-8")
    for a, b in zip(s, s[1:]):                     # WTF-8: a pair is one 4-byte sequence, never two halves
        if 0xD800 <= ord(a) <= 0xDBFF and 0xDC00 <= ord(b) <= 0xDFFF:
            raise ValueError("not WTF-8: a surrogate pair spelled as two halves")
    return "".join(chr(t.get(ord(ch), ord(ch))) if ord(ch) < 0x10000 else ch for ch in s).encode("utf-8", "surrogatepass")


def name_hash(key, name, fold):
    k = fold_name(name) if fold else name
    return struct.unpack("<Q", hashlib.sha512(key + k).digest()[:8])[0]


# ---- layout ----
class Layout:
    def __init__(self, L):
        if L < 512:
            sys.exit("c2fs: a volume needs at least 512 blocks (2 MiB)")
        if L > 1 << 44:
            raise ValueError("c2fs: a volume can't be over 2^44 blocks")
        self.L = L
        self.jlen = min(max(L // 64, 256), 8192, L // 4)
        # The format's procedure (section 1): the smallest G that fits. Fitting
        # only turns from no to yes as G grows, so a binary search finds it.
        def attempt(G):
            g0 = 2 + G + self.jlen
            if g0 + 1 >= L:
                return True, None                  # stop: nothing fits
            n = L - 1 - g0                         # blocks g0 .. L-2
            bpg = min(n, 32768)
            ipg = min(max(bpg // 4 // 16 * 16, 16), 32768)
            T = ipg // 16
            groups = n // bpg + (1 if n % bpg >= 2 + T + 1 else 0)
            return (groups + 63) // 64 <= G, (g0, bpg, ipg, T, groups)
        lo, hi = 1, 1 << 24
        while lo < hi:
            mid = (lo + hi) // 2
            if attempt(mid)[0]:
                hi = mid
            else:
                lo = mid + 1
        ok, got = attempt(lo)
        if not ok or got is None or got[1] < 2 + got[3] + 1:
            raise ValueError(f"c2fs: no layout fits {L} blocks")
        G = lo
        g0, bpg, ipg, T, groups = got
        self.G, self.group0, self.bpg, self.groups = G, g0, bpg, groups
        self.ipg, self.itable = ipg, T
        self.inodes = groups * ipg

    def group_start(self, g):
        return self.group0 + g * self.bpg

    def group_blocks(self, g):
        if g < self.groups - 1:
            return self.bpg
        return min(self.bpg, self.L - 1 - self.group_start(g))   # the last may be shorter

    def data_start(self, g):
        return self.group_start(g) + 2 + self.itable

    def inode_place(self, ino):
        g, i = divmod(ino - 1, self.ipg)
        return g, self.group_start(g) + 2 + i // 16, (i % 16) * 256


# ---- the in-memory tree mkfs writes ----
class Node:
    def __init__(self, kind, mode=0o644, uid=0, gid=0, times=None, data=b"", target=b"", path=None, size=None,
                 flags=0):
        self.kind, self.mode, self.uid, self.gid, self.flags = kind, mode, uid, gid, flags
        self.times = times or (0, 0, 0, 0)         # atime, mtime, ctime, btime (ns)
        self.data, self.target, self.path, self.size = data, target, path, size
        self.children = {}                         # name bytes -> Node (directories)
        self.chunks = None                         # {file block: bytes} for a sparse file built in code
        self.ino = 0


def tree_from_dir(path, keep_owners=False, warn=print):
    st = os.lstat(path)
    root = Node(T_DIR, stat.S_IMODE(st.st_mode), *(_owner(st, keep_owners)), times=_times(st))
    _fill(root, path, keep_owners, warn)
    return root


def _owner(st, keep):
    return (st.st_uid, st.st_gid) if keep else (0, 0)


def _times(st):
    b = getattr(st, "st_birthtime", None)
    return (st.st_atime_ns, st.st_mtime_ns, st.st_ctime_ns, int(b * 1e9) if b else st.st_mtime_ns)


def _fill(node, path, keep, warn):
    for name in sorted(os.listdir(path)):
        p = os.path.join(path, name)
        st = os.lstat(p)
        nb = os.fsencode(name)
        if len(nb) > 255:
            warn(f"c2fs: skipped (name over 255 bytes): {p}")
            continue
        args = dict(mode=stat.S_IMODE(st.st_mode), times=_times(st))
        uid, gid = _owner(st, keep)
        if stat.S_ISDIR(st.st_mode):
            c = Node(T_DIR, uid=uid, gid=gid, **args)
            _fill(c, p, keep, warn)
        elif stat.S_ISREG(st.st_mode):
            c = Node(T_FILE, uid=uid, gid=gid, path=p, size=st.st_size, **args)
        elif stat.S_ISLNK(st.st_mode):
            c = Node(T_LINK, uid=uid, gid=gid, target=os.fsencode(os.readlink(p)), **args)
        else:
            warn(f"c2fs: skipped (not a file, folder or link): {p}")
            continue
        node.children[nb] = c


# ---- the writer ----
class Writer:
    def __init__(self, f, base, L, label=b"", fold=False, seed=None, now_ns=None):
        self.f, self.base, self.lay = f, base, Layout(L)
        r = random.Random(seed) if seed is not None else None
        rnd = (lambda n: bytes(r.getrandbits(8) for _ in range(n))) if r else os.urandom
        self.uuid, self.hkey = rnd(16), rnd(16)
        self.label, self.fold = label[:32], fold
        self.now = now_ns if now_ns is not None else time.time_ns()
        self.meta = {}                             # block -> bytes (metadata, written at the end)
        self.used = [bytearray(BS) for _ in range(self.lay.groups)]
        self.iused = [bytearray(BS) for _ in range(self.lay.groups)]
        self.inodes = {}                           # ino -> 256 bytes
        self.dirs = [0] * self.lay.groups
        self.next_ino = ROOT_INO
        self.cur_group, self.cur = 0, self.lay.data_start(0)
        for g in range(self.lay.groups):
            n = self.lay.group_blocks(g)
            for b in range(2 + self.lay.itable):
                self._mark(g, b)
            for b in range(n, BS * 8):
                self._mark(g, b)
        self._imark(0, 0)                          # inode 1: reserved

    def _mark(self, g, i):
        self.used[g][i // 8] |= 1 << (i % 8)

    def _imark(self, g, i):
        self.iused[g][i // 8] |= 1 << (i % 8)

    def alloc_run(self, want):
        """Up to want contiguous blocks: (start, n)."""
        lay = self.lay
        while self.cur_group < lay.groups:
            g = self.cur_group
            end = lay.group_start(g) + lay.group_blocks(g)
            if self.cur < end:
                n = min(want, end - self.cur)
                s = self.cur
                for b in range(s, s + n):
                    self._mark(g, b - lay.group_start(g))
                self.cur += n
                return s, n
            self.cur_group += 1
            if self.cur_group < lay.groups:
                self.cur = lay.data_start(self.cur_group)
        sys.exit("c2fs: the volume is full")

    def alloc1(self):
        return self.alloc_run(1)[0]

    def new_ino(self):
        ino = self.next_ino
        self.next_ino += 1
        if ino > self.lay.inodes:
            sys.exit("c2fs: out of inodes")
        g, i = divmod(ino - 1, self.lay.ipg)
        self._imark(g, i)
        return ino

    def write_data(self, blk, data):
        self.f.seek(self.base + blk * BS)
        self.f.write(data)

    # extents and their tree
    def extent_root(self, ino, extents):
        """The data area's extent root for this extent list, tree blocks
        made as needed. Returns (bytes, tree blocks)."""
        ext = lambda e: struct.pack("<QQII", e[0], e[1], e[2], 0)
        if len(extents) <= ROOT_EXT_MAX:
            body = b"".join(ext(e) for e in extents)
            return struct.pack("<HHHH", EX_MAGIC, 0, len(extents), ROOT_EXT_MAX) + body, 0
        tree = 0
        level = []                                 # (first logical, block)
        for i in range(0, len(extents), EXT_LEAF_MAX):
            chunk = extents[i:i + EXT_LEAF_MAX]
            b = self.alloc1()
            tree += 1
            self.meta[b] = self.tree_node(EXTN_MAGIC, b, ino, 0, len(chunk), EXT_LEAF_MAX, b"".join(ext(e) for e in chunk))
            level.append((chunk[0][0], b))
        depth = 1
        while len(level) > ROOT_INDEX_MAX:
            nxt = []
            for i in range(0, len(level), EXT_INDEX_MAX):
                chunk = level[i:i + EXT_INDEX_MAX]
                b = self.alloc1()
                tree += 1
                body = b"".join(struct.pack("<QQ", k, c) for k, c in chunk)
                self.meta[b] = self.tree_node(EXTN_MAGIC, b, ino, depth, len(chunk), EXT_INDEX_MAX, body)
                nxt.append((chunk[0][0], b))
            level = nxt
            depth += 1
        body = b"".join(struct.pack("<QQ", k, c) for k, c in level)
        return struct.pack("<HHHH", EX_MAGIC, depth, len(level), ROOT_INDEX_MAX) + body, tree

    def tree_node(self, magic, blk, owner, depth, count, mx, body):
        n = bytearray(BS)
        struct.pack_into("<IIQQHHHH", n, 0, magic, 0, blk, owner, depth, count, mx, 0)
        n[32:32 + len(body)] = body
        struct.pack_into("<I", n, 4, obj_crc(self.uuid, blk, n, 4))
        return bytes(n)

    def inode(self, ino, kind, mode, uid, gid, flags, nlink, size, blocks, times, area):
        i = bytearray(256)
        struct.pack_into("<IIQIHHIIIIQQqqqqQQ", i, 0, IN_MAGIC, 0, ino, 1, kind, mode & 0o7777, uid, gid, flags, nlink,
                         size, blocks, times[0], times[1], times[2], times[3], 0, 0)
        i[104:104 + len(area)] = area
        struct.pack_into("<I", i, 4, obj_crc(self.uuid, ino, i, 4))
        self.inodes[ino] = bytes(i)

    # files, links, directories
    def put_file(self, node, ino):
        extents, nblocks, size = [], 0, 0
        src = open(node.path, "rb") if node.path else None
        data = node.data
        lblk = 0
        pieces = iter(sorted(node.chunks.items())) if node.chunks is not None else None
        while True:
            if pieces is not None:
                nxt = next(pieces, None)
                if nxt is None:
                    break
                lblk, chunk = nxt
                size = max(size, lblk * BS + len(chunk))
            else:
                chunk = src.read(BS) if src else data[lblk * BS:(lblk + 1) * BS]
                if not chunk:
                    break
                size += len(chunk)
            if chunk.count(0) != len(chunk):       # all zero: a hole
                b = self.alloc1()
                self.write_data(b, chunk + bytes(BS - len(chunk)))
                nblocks += 1
                if extents and extents[-1][0] + extents[-1][2] == lblk and extents[-1][1] + extents[-1][2] == b \
                        and extents[-1][2] < (1 << 31):
                    extents[-1][2] += 1
                else:
                    extents.append([lblk, b, 1])
            lblk += 1
        if src:
            src.close()
        if node.size is not None and node.path is None and node.size > size:
            size = node.size                       # a sparse tail given by size
        area, tree = self.extent_root(ino, [tuple(e) for e in extents])
        self.inode(ino, T_FILE, node.mode, node.uid, node.gid, node.flags, 1, size, nblocks + tree, node.times, area)

    def put_link(self, node, ino):
        t = node.target
        if not 1 <= len(t) <= 4095:
            sys.exit("c2fs: a link target must be 1..4095 bytes")
        if len(t) <= INLINE_MAX:
            self.inode(ino, T_LINK, 0o777, node.uid, node.gid, F_INLINE, 1, len(t), 0, node.times, t)
        else:
            b = self.alloc1()
            self.write_data(b, t + bytes(BS - len(t)))
            area, tree = self.extent_root(ino, [(0, b, 1)])
            self.inode(ino, T_LINK, 0o777, node.uid, node.gid, 0, 1, len(t), 1 + tree, node.times, area)

    def put_dir(self, node, ino, fold, parent):
        g = (ino - 1) // self.lay.ipg
        self.dirs[g] += 1
        flags = (node.flags & ~F_FOLD) | (F_FOLD if fold else 0)
        recs, seen = [], {}
        for name, child in node.children.items():
            if not 1 <= len(name) <= 255 or b"/" in name or b"\0" in name:
                sys.exit(f"c2fs: a bad name: {name!r}")
            key = fold_name(name) if fold else name
            if key in seen:
                sys.exit(f"c2fs: {name!r} and {seen[key]!r} are the same name in a folding directory")
            seen[key] = name
            recs.append([name_hash(self.hkey, name, fold), 0, child.kind, name, child.ino])
        recs.sort(key=lambda r: (r[0], r[3]))
        for i in range(1, len(recs)):
            if recs[i][0] == recs[i - 1][0]:
                recs[i][1] = recs[i - 1][1] + 1
        root, depth, tree = 0, 0, 0
        if recs:
            leaves, cur, used = [], [], 40
            for r in recs:
                need = 2 + 24 + len(r[3])
                if used + need > BS:
                    leaves.append(cur)
                    cur, used = [], 40
                cur.append(r)
                used += need
            leaves.append(cur)
            blocks = [self.alloc1() for _ in leaves]
            tree += len(blocks)
            for k, (b, lr) in enumerate(zip(blocks, leaves)):
                n = bytearray(BS)
                start = BS
                offs = []
                for r in lr:
                    rec = struct.pack("<QIHHQ", r[0], r[1], r[2], len(r[3]), r[4]) + r[3]
                    start -= len(rec)
                    n[start:start + len(rec)] = rec
                    offs.append(start)
                nxt = blocks[k + 1] if k + 1 < len(blocks) else 0
                struct.pack_into("<IIQQHHHHQ", n, 0, DIRN_MAGIC, 0, b, ino, 0, len(lr), start, 0, nxt)
                for j, o in enumerate(offs):
                    struct.pack_into("<H", n, 40 + 2 * j, o)
                struct.pack_into("<I", n, 4, obj_crc(self.uuid, b, n, 4))
                self.meta[b] = bytes(n)
            level = [((lr[0][0], lr[0][1]), b) for b, lr in zip(blocks, leaves)]
            while len(level) > 1:
                depth += 1
                nxt_level = []
                for i in range(0, len(level), DIR_INTERNAL_MAX):
                    chunk = level[i:i + DIR_INTERNAL_MAX]
                    b = self.alloc1()
                    tree += 1
                    n = bytearray(BS)
                    struct.pack_into("<IIQQHHHHQ", n, 0, DIRN_MAGIC, 0, b, ino, depth, len(chunk), 0, 0, 0)
                    for j, ((h, s), c) in enumerate(chunk):
                        struct.pack_into("<QIIQ", n, 40 + 24 * j, h, s, 0, c)
                    struct.pack_into("<I", n, 4, obj_crc(self.uuid, b, n, 4))
                    self.meta[b] = bytes(n)
                    nxt_level.append((chunk[0][0], b))
                level = nxt_level
            root = level[0][1]
        area = struct.pack("<QHHIQQ", root, depth, 0, 0, len(recs), parent)
        self.inode(ino, T_DIR, node.mode, node.uid, node.gid, flags, 1, len(recs), tree, node.times, area)

    def put_tree(self, root):
        root.ino = self.new_ino()
        assert root.ino == ROOT_INO

        def number(n):                             # inode numbers first, so entries can name them
            for c in n.children.values():
                c.ino = self.new_ino()
            for c in n.children.values():
                if c.kind == T_DIR:
                    number(c)
        number(root)

        def emit(n, fold, parent):
            fold = fold or bool(n.flags & F_FOLD)  # a folding directory's subdirectories fold too
            for c in n.children.values():
                if c.kind == T_DIR:
                    emit(c, fold, n.ino)
                elif c.kind == T_FILE:
                    self.put_file(c, c.ino)
                else:
                    self.put_link(c, c.ino)
            self.put_dir(n, n.ino, fold, parent)
        emit(root, self.fold or bool(root.flags & F_FOLD), ROOT_INO)

    def finish(self):
        lay = self.lay
        free_b = free_i = 0
        gdt = bytearray(lay.G * BS)
        for g in range(lay.groups):
            gs = lay.group_start(g)
            n = lay.group_blocks(g)
            fb = sum(1 for i in range(n) if not self.used[g][i // 8] >> (i % 8) & 1)
            fi = sum(1 for i in range(lay.ipg) if not self.iused[g][i // 8] >> (i % 8) & 1)
            free_b += fb
            free_i += fi
            self.meta[gs] = bytes(self.used[g])
            self.meta[gs + 1] = bytes(self.iused[g])
            for t in range(lay.itable):            # the inode table, zero where unused
                blk = bytearray(BS)
                for k in range(16):
                    ino = g * lay.ipg + t * 16 + k + 1
                    if ino in self.inodes:
                        blk[k * 256:(k + 1) * 256] = self.inodes[ino]
                if any(blk):
                    self.meta[gs + 2 + t] = bytes(blk)
            d = bytearray(64)
            struct.pack_into("<QQQIIIIII", d, 0, gs, gs + 1, gs + 2, n, fb, fi, self.dirs[g],
                             crc_block(self.uuid, gs, self.used[g]),
                             crc_block(self.uuid, gs + 1, self.iused[g]))
            struct.pack_into("<I", d, 60, obj_crc(self.uuid, g, d, 60))
            gdt[g * 64:(g + 1) * 64] = d
        for k in range(lay.G):
            self.meta[2 + k] = bytes(gdt[k * BS:(k + 1) * BS])
        for blk in (1, lay.L - 1):
            self.meta[blk] = self.superblock(blk, free_b, free_i)
        for blk in sorted(self.meta):
            self.write_data(blk, self.meta[blk])

    def superblock(self, blk, free_b, free_i):
        lay = self.lay
        s = bytearray(BS)
        struct.pack_into("<IIQQQIIQQIIIIQIIQQIIQQQ", s, 0, SB_MAGIC, 1, 0, 0, INCOMPAT_JOURNAL, BS, 256, lay.L,
                         lay.inodes, lay.bpg, lay.ipg, lay.groups, lay.G, 2 + lay.G, lay.jlen, 1, ROOT_INO, 0, 1, 0,
                         1, 0, 0)
        s[136:152] = self.uuid
        s[152:168] = self.hkey
        s[168:168 + len(self.label)] = self.label
        struct.pack_into("<qqqQQQ", s, 200, self.now, 0, self.now, free_b, free_i, lay.group0)
        struct.pack_into("<I", s, 508, obj_crc(self.uuid, blk, s[:512], 508))
        return bytes(s)


def crc_block(vol_uuid, blk, data):
    return crc32c(bytes(data), crc32c(struct.pack("<Q", blk), crc32c(vol_uuid)))


def mkfs_tree(f, base, L, root, **kw):
    """Write a volume holding root (a Node tree) at byte base of the open
    file f, L blocks long. Returns the Writer (its uuid, layout...)."""
    w = Writer(f, base, L, **kw)
    w.put_tree(root)
    w.finish()
    return w


# ---- the reader (written apart from the writer above) ----
class C2fsError(Exception):
    pass


class Volume:
    def __init__(self, f, base, nblocks, allow_journal=False):
        self.f, self.base, self.nblocks = f, base, nblocks
        self.used_backup = False
        if nblocks < 512:
            raise C2fsError("too small for a volume")
        sb = self._sb(1)
        if sb == "nosys":                          # valid, asking for more than we know: never an older backup
            raise C2fsError("the volume uses features this tool doesn't know")
        if sb is None:
            sb = self._sb(nblocks - 1)
            self.used_backup = True
        if sb == "nosys":
            raise C2fsError("the volume uses features this tool doesn't know")
        if sb is None:
            raise C2fsError("no valid superblock")
        self.sb = sb
        self.overlay = {}                          # home block -> bytes replayed from the journal
        self.replayed = 0
        if sb["incompat"] & INCOMPAT_RECOVER or sb["jtail"] != sb["jhead"]:
            if not allow_journal:
                raise C2fsError("the volume wasn't unmounted cleanly: its journal may hold transactions "
                                "(mount it read-write in C2O first, or use fsck)")
            self.replay()

    def replay(self):
        """Format section 8: every valid transaction from the tail, into memory (nothing is written)."""
        sb, L = self.sb, self.sb["L"]
        J, jlen = sb["jstart"], sb["jlen"]
        off, seq = sb["jtail"], sb["jseq"]

        def home_ok(h):
            return 1 <= h < L - 1 and not J <= h < J + jlen

        def jblock(o):
            return bytes(self.block(J + o)) if 0 <= o < jlen else None

        while True:
            at, body, copies, ok = off, [], [], False
            while True:
                d = jblock(at)
                if d is None or len(body) >= jlen:
                    break
                magic, crc, bseq = struct.unpack_from("<IIQ", d, 0)
                if bseq != seq or obj_crc(sb["uuid"], seq, d, 4) != crc:
                    break
                if magic == JC_MAGIC:
                    nblocks, bcrc = struct.unpack_from("<II", d, 16)
                    c = crc32c(struct.pack("<Q", seq), crc32c(sb["uuid"]))
                    for b in body:
                        c = crc32c(b, c)
                    ok = body != [] and nblocks == len(body) and bcrc == c
                    at += 1
                    break
                if magic != JD_MAGIC:
                    break
                count = struct.unpack_from("<I", d, 16)[0]
                tags = struct.unpack_from(f"<{min(count, JD_TAGS)}Q", d, 32) if 1 <= count <= JD_TAGS else ()
                if not tags or not all(home_ok(t) for t in tags) or at + 1 + count >= jlen:
                    break
                body.append(d)
                for k, t in enumerate(tags):
                    c = jblock(at + 1 + k)
                    body.append(c)
                    copies.append((t, c))
                at += 1 + count
            if not ok:
                break
            for t, c in copies:
                self.overlay[t] = c
            self.replayed += 1
            off, seq = at, seq + 1
        if 1 in self.overlay:                      # the superblock as the last transaction left it
            sb2 = self._sb(1)
            if isinstance(sb2, dict):
                sb2["jseq"], sb2["jtail"], sb2["jhead"] = seq, 0, 0
                self.sb = sb2

    def block(self, n):
        if not 0 <= n < self.nblocks:
            raise C2fsError(f"block {n} outside the volume")
        if n in getattr(self, "overlay", {}):
            return self.overlay[n]
        self.f.seek(self.base + n * BS)
        d = self.f.read(BS)
        return d + bytes(BS - len(d))

    def _sb(self, blk):
        if blk >= self.nblocks:
            return None
        d = self.block(blk)[:512]
        f = struct.unpack_from("<IIQQQIIQQIIIIQIIQQIIQQQ", d, 0)
        names = ("magic version compat rocompat incompat bs isize L inodes bpg ipg groups G jstart jlen fold root "
                 "orphan state mounts jseq jtail jhead").split()
        sb = dict(zip(names, f))
        sb["uuid"], sb["hkey"] = d[136:152], d[152:168]
        sb["label"] = d[168:200].rstrip(b"\0")
        sb["created"], sb["mounted"], sb["written"], sb["free_blocks"], sb["free_inodes"], sb["group0"] = \
            struct.unpack_from("<qqqQQQ", d, 200)
        crc = struct.unpack_from("<I", d, 508)[0]
        if sb["magic"] != SB_MAGIC or sb["version"] != 1 or obj_crc(sb["uuid"], blk, d, 508) != crc:
            return None
        if sb["bs"] != BS or sb["isize"] != 256 or sb["L"] != self.nblocks or blk not in (1, sb["L"] - 1):
            return None                            # a volume fills its partition; the backup is in its last block
        try:
            lay = Layout(sb["L"])
        except (ValueError, SystemExit):
            return None
        want = dict(G=lay.G, jstart=2 + lay.G, jlen=lay.jlen, bpg=lay.bpg, ipg=lay.ipg, groups=lay.groups,
                    inodes=lay.inodes, group0=lay.group0, root=ROOT_INO)
        if any(sb[k] != v for k, v in want.items()):
            return None
        if sb["incompat"] & ~(INCOMPAT_JOURNAL | INCOMPAT_RECOVER) or sb["fold"] != 1:
            return "nosys"
        return sb

    def crc(self, number, data, field):
        return obj_crc(self.sb["uuid"], number, data, field)

    def gd(self, g):
        if not 0 <= g < self.sb["groups"]:
            raise C2fsError(f"group {g}")
        d = self.block(2 + g // 64)[(g % 64) * 64:(g % 64 + 1) * 64]
        if self.crc(g, d, 60) != struct.unpack_from("<I", d, 60)[0]:
            raise C2fsError(f"group {g}: bad descriptor checksum")
        bb, ib, it, n, fb, fi, dirs, bcrc, icrc = struct.unpack_from("<QQQIIIIII", d, 0)
        return dict(bb=bb, ib=ib, it=it, n=n, free_blocks=fb, free_inodes=fi, dirs=dirs, bcrc=bcrc, icrc=icrc)

    def inode(self, ino):
        sb = self.sb
        if not 1 <= ino <= sb["inodes"]:
            raise C2fsError(f"inode {ino} out of range")
        g, i = divmod(ino - 1, sb["ipg"])
        gd = self.gd(g)
        d = self.block(gd["it"] + i // 16)[(i % 16) * 256:(i % 16 + 1) * 256]
        f = struct.unpack_from("<IIQIHHIIIIQQqqqqQQ", d, 0)
        n = dict(zip("magic crc ino gen type mode uid gid flags nlink size blocks atime mtime ctime btime xattr orphan"
                     .split(), f))
        if n["magic"] != IN_MAGIC or n["ino"] != ino or self.crc(ino, d, 4) != n["crc"]:
            raise C2fsError(f"inode {ino}: bad magic, number or checksum")
        if n["type"] not in (T_FILE, T_DIR, T_LINK):
            raise C2fsError(f"inode {ino}: unknown type {n['type']}")
        n["area"] = d[104:256]
        return n

    def extents(self, n):
        """Every extent of a file or link, checked, in order."""
        out = []
        a = n["area"]
        magic, depth, count, mx = struct.unpack_from("<HHHH", a, 0)
        if magic != EX_MAGIC or count > mx or mx != (ROOT_EXT_MAX if depth == 0 else ROOT_INDEX_MAX):
            raise C2fsError(f"inode {n['ino']}: bad extent root")
        self._ext_entries(n["ino"], a[8:], depth, count, out, None)
        last = -1
        for lb, pb, ln in out:
            if lb <= last or not 0 < ln <= 1 << 31 or lb + ln > 1 << 64 or not self.data_run(pb, ln):
                raise C2fsError(f"inode {n['ino']}: a bad extent")
            last = lb + ln - 1
        return out

    def data_run(self, pb, ln):
        """pb .. pb+ln-1 all in one group's data area (not its bitmaps or inode table)."""
        sb = self.sb
        if pb < sb["group0"]:
            return False
        g, off = divmod(pb - sb["group0"], sb["bpg"])
        lay = Layout(sb["L"])
        return g < sb["groups"] and off >= 2 + lay.itable and off + ln <= lay.group_blocks(g)

    def _ext_entries(self, ino, body, depth, count, out, parent_depth):
        if depth == 0:
            for k in range(count):
                lb, pb, ln, fl = struct.unpack_from("<QQII", body, 24 * k)
                out.append((lb, pb, ln))
            return
        for k in range(count):
            lb, child = struct.unpack_from("<QQ", body, 16 * k)
            if not self.data_run(child, 1):
                raise C2fsError(f"inode {ino}: extent node {child} outside the data area")
            d = self.block(child)
            magic, crc, blk, owner, cdepth, ccount, cmax = struct.unpack_from("<IIQQHHH", d, 0)
            if magic != EXTN_MAGIC or blk != child or owner != ino or cdepth != depth - 1 or self.crc(child, d, 4) != crc:
                raise C2fsError(f"inode {ino}: bad extent node {child}")
            if ccount > cmax or cmax != (EXT_LEAF_MAX if cdepth == 0 else EXT_INDEX_MAX):
                raise C2fsError(f"inode {ino}: extent node {child} too full")
            self._ext_entries(ino, d[32:], cdepth, ccount, out, depth)

    def read_file(self, n):
        data = bytearray(n["size"])
        for lb, pb, ln in self.extents(n):
            for k in range(ln):
                at = (lb + k) * BS
                if at >= n["size"]:
                    break
                chunk = self.block(pb + k)
                data[at:at + BS] = chunk[:min(BS, n["size"] - at)]
        return bytes(data)

    def readlink(self, n):
        if n["flags"] & F_INLINE:
            return n["area"][:n["size"]]
        return self.read_file(n)

    def entries(self, n):
        """(name, ino, type) of a directory, in key order; every node checked."""
        root, depth, _, _, count = struct.unpack_from("<QHHIQ", n["area"], 0)
        out = []
        if root:
            self._dir_walk(n["ino"], root, depth, out, n["flags"] & F_FOLD)
        if len(out) != count or len(out) != n["size"]:
            raise C2fsError(f"directory {n['ino']}: {len(out)} entries, the inode says {count}")
        keys = [(h, s) for h, s, _, _, _ in out]
        if keys != sorted(keys) or len(set(keys)) != len(keys):
            raise C2fsError(f"directory {n['ino']}: keys out of order")
        if root:                                   # the leaves' next pointers: in order, ending in 0
            leaves = []
            self._leaves(root, depth, leaves)
            for a, b in zip(leaves, leaves[1:] + [0]):
                if struct.unpack_from("<Q", self.block(a), 32)[0] != b:
                    raise C2fsError(f"directory {n['ino']}: leaf {a}'s next isn't the leaf after it")
        return [(nm, ino, t) for _, _, nm, ino, t in out]

    def _leaves(self, blk, depth, out):
        if not depth:
            out.append(blk)
            return
        d = self.block(blk)
        for k in range(struct.unpack_from("<H", d, 26)[0]):
            self._leaves(struct.unpack_from("<Q", d, 40 + 24 * k + 16)[0], depth - 1, out)

    def _dir_walk(self, owner, blk, depth, out, fold):
        if not self.data_run(blk, 1):
            raise C2fsError(f"directory {owner}: node {blk} outside the data area")
        d = self.block(blk)
        magic, crc, b, own, dd, count, start, _, nxt = struct.unpack_from("<IIQQHHHHQ", d, 0)
        if magic != DIRN_MAGIC or b != blk or own != owner or dd != depth or self.crc(blk, d, 4) != crc:
            raise C2fsError(f"directory {owner}: bad node {blk}")
        if depth > 0:
            if count > DIR_INTERNAL_MAX:
                raise C2fsError(f"directory {owner}: node {blk} too full")
            if count < 1:
                raise C2fsError(f"directory {owner}: empty node {blk}")
            for k in range(count):
                h, s, _, child = struct.unpack_from("<QIIQ", d, 40 + 24 * k)
                before = len(out)
                self._dir_walk(owner, child, depth - 1, out, fold)
                # The separator: the smallest key below it, and below the next one's.
                if len(out) == before or (out[before][0], out[before][1]) != (h, s):
                    raise C2fsError(f"directory {owner}: node {blk} entry {k}'s key isn't its child's first")
            return
        if count < 1 or 40 + 2 * count > start or start > BS:
            raise C2fsError(f"directory {owner}: leaf {blk} empty or overlapping itself")
        used = 0
        for k in range(count):
            o = struct.unpack_from("<H", d, 40 + 2 * k)[0]
            if o < start or o + 24 > BS:
                raise C2fsError(f"directory {owner}: a record outside leaf {blk}")
            h, s, t, ln, ino = struct.unpack_from("<QIHHQ", d, o)
            if not 1 <= ln <= 255 or o + 24 + ln > BS:
                raise C2fsError(f"directory {owner}: a bad name length in leaf {blk}")
            used += 24 + ln
            if used > BS - start:
                raise C2fsError(f"directory {owner}: leaf {blk}'s records overlap")
            name = d[o + 24:o + 24 + ln]
            if t not in (T_FILE, T_DIR, T_LINK):
                raise C2fsError(f"directory {owner}: {name!r} has an unknown type {t}")
            try:
                good = name_hash(self.sb["hkey"], name, fold) == h
            except ValueError:
                raise C2fsError(f"directory {owner}: {name!r} isn't WTF-8 in a folding directory")
            if not good:
                raise C2fsError(f"directory {owner}: {name!r} has the wrong hash")
            out.append((h, s, name, ino, t))

    def lookup(self, path):
        n = self.inode(self.sb["root"])
        for part in [p for p in path.encode().split(b"/") if p]:
            if n["type"] != T_DIR:
                raise C2fsError(f"{path}: not a directory on the way")
            fold = n["flags"] & F_FOLD
            try:
                key = fold_name(part) if fold else part
            except ValueError:
                raise C2fsError(f"{path}: not WTF-8 (a folding directory)")
            hit = [ino for nm, ino, _ in self.entries(n) if (fold_name(nm) if fold else nm) == key]
            if not hit:
                raise C2fsError(f"{path}: no such file")
            n = self.inode(hit[0])
        return n


def fsck(v):
    """Every rule the format states, over the whole volume: problems (list)."""
    sb, bad = v.sb, []
    L = sb["L"]
    lay = Layout(L)
    for k in ("G", "jlen", "groups", "ipg", "bpg"):
        want = {"G": lay.G, "jlen": lay.jlen, "groups": lay.groups, "ipg": lay.ipg, "bpg": lay.bpg}[k]
        if sb[k] != want:
            bad.append(f"superblock {k} {sb[k]}, the layout says {want}")
    if sb["jtail"] != sb["jhead"]:
        bad.append("the journal has records to replay")
    # The backup superblock: the primary's fields, in the last block.
    try:
        bk = v._sb(L - 1)
    except C2fsError:
        bk = None
    if not isinstance(bk, dict):
        bad.append("the backup superblock is missing or bad")
    else:
        for k in ("uuid", "hkey", "L", "inodes", "G", "jlen", "groups", "label"):
            if bk[k] != sb[k]:
                bad.append(f"the backup superblock's {k} differs")
    owned = {}                                     # block -> what holds it

    def own(b, who):
        if b in owned:
            bad.append(f"block {b} held by {owned[b]} and {who}")
        owned[b] = who

    used_inodes = set()
    free_b_total, free_i_total, dirs_by_group = [0], [0], {}
    for b in range(0, lay.group0):                 # superblock area, descriptor table, journal
        own(b, "the volume's own blocks")
    own(L - 1, "the backup superblock")
    for g in range(sb["groups"]):
        try:
            gd = v.gd(g)
        except C2fsError as e:
            bad.append(str(e))
            continue
        gs = lay.group_start(g)
        if (gd["bb"], gd["ib"], gd["it"], gd["n"]) != (gs, gs + 1, gs + 2, lay.group_blocks(g)):
            bad.append(f"group {g}: descriptor places")
        bm, im = v.block(gd["bb"]), v.block(gd["ib"])
        if crc_block(sb["uuid"], gd["bb"], bm) != gd["bcrc"] or crc_block(sb["uuid"], gd["ib"], im) != gd["icrc"]:
            bad.append(f"group {g}: bitmap checksum")
        for i in range(sb["ipg"]):
            if im[i // 8] >> (i % 8) & 1:
                used_inodes.add(g * sb["ipg"] + i + 1)
        if any(im[i // 8] >> (i % 8) & 1 for i in range(sb["ipg"], BS * 8)):
            bad.append(f"group {g}: inode bitmap bits past the last inode")
        if not all(bm[i // 8] >> (i % 8) & 1 for i in range(lay.group_blocks(g), BS * 8)):
            bad.append(f"group {g}: block bitmap bits past the group's end not set")
        fb = sum(1 for i in range(lay.group_blocks(g)) if not bm[i // 8] >> (i % 8) & 1)
        fi = sum(1 for i in range(sb["ipg"]) if not im[i // 8] >> (i % 8) & 1)
        if (gd["free_blocks"], gd["free_inodes"]) != (fb, fi):
            bad.append(f"group {g}: descriptor says {gd['free_blocks']} blocks, {gd['free_inodes']} inodes free; "
                       f"the bitmaps say {fb}, {fi}")
        free_b_total[0] += gd["free_blocks"]
        free_i_total[0] += gd["free_inodes"]
        dirs_by_group[g] = gd["dirs"]
        for b in range(2 + lay.itable):
            own(gs + b, f"group {g} metadata")
    reach, nlinks = set(), {}

    def walk(ino, kind_expected, parent=None):
        try:
            n = v.inode(ino)
        except C2fsError as e:
            bad.append(str(e))
            return
        if n["type"] != kind_expected:
            bad.append(f"inode {ino}: type {n['type']}, its entry says {kind_expected}")
        if parent is not None:
            nlinks[ino] = nlinks.get(ino, 0) + 1
        if n["type"] == T_DIR and parent is not None:
            p = struct.unpack_from("<Q", n["area"], 24)[0]
            if p != parent:
                bad.append(f"directory {ino}: parent {p}, but directory {parent} names it")
        if ino in reach:
            return
        reach.add(ino)
        tree = 0
        try:
            if n["type"] == T_DIR:
                root, depth, _, _, _ = struct.unpack_from("<QHHIQ", n["area"], 0)
                stack = [(root, depth)] if root else []
                while stack:
                    b, dpt = stack.pop()
                    own(b, f"directory {ino}")
                    tree += 1
                    if dpt:
                        d = v.block(b)
                        cnt = struct.unpack_from("<H", d, 26)[0]
                        for k in range(cnt):
                            stack.append((struct.unpack_from("<Q", d, 40 + 24 * k + 16)[0], dpt - 1))
                for nm, cino, t in v.entries(n):
                    walk(cino, t, ino)
            elif n["type"] == T_LINK and n["flags"] & F_INLINE:
                if not 1 <= n["size"] <= INLINE_MAX:
                    bad.append(f"link {ino}: inline length")
            else:
                for lb, pb, ln in v.extents(n):
                    for k in range(ln):
                        own(pb + k, f"inode {ino}")
                    tree += ln
                a = n["area"]
                depth = struct.unpack_from("<H", a, 2)[0]
                if depth:
                    stack = [(struct.unpack_from("<Q", a, 8 + 16 * k + 8)[0], depth) for k in
                             range(struct.unpack_from("<H", a, 4)[0])]
                    while stack:
                        b, dpt = stack.pop()
                        own(b, f"inode {ino} tree")
                        tree += 1
                        if dpt > 1:
                            d = v.block(b)
                            for k in range(struct.unpack_from("<H", d, 26)[0]):
                                stack.append((struct.unpack_from("<Q", d, 32 + 16 * k + 8)[0], dpt - 1))
            if tree != n["blocks"]:
                bad.append(f"inode {ino}: holds {tree} blocks, says {n['blocks']}")
        except C2fsError as e:
            bad.append(str(e))

    walk(sb["root"], T_DIR, sb["root"])
    nlinks[sb["root"]] = 1                         # the root's one name is the volume's
    # The orphan list: inodes with no names, waiting for their last close (format section 7).
    o, steps = sb["orphan"], 0
    while o and steps <= sb["inodes"]:
        steps += 1
        try:
            on = v.inode(o)
        except C2fsError as e:
            bad.append(f"orphan list: {e}")
            break
        if on["nlink"] == 0:
            if o in reach:
                bad.append(f"orphan list: inode {o} has names but says 0")
                break
            walk(o, on["type"])
            nlinks[o] = 0
        elif o not in reach:                       # a file part-way through shrinking keeps its names
            bad.append(f"orphan list: inode {o} says {on['nlink']} names, none found")
            break
        o = on["orphan"]
    if o:
        bad.append("orphan list: a loop")
    # The hints are written at a clean unmount; a volume left mounted (RECOVER) may have older ones.
    if not sb["incompat"] & INCOMPAT_RECOVER and \
            (free_b_total[0], free_i_total[0]) != (sb["free_blocks"], sb["free_inodes"]):
        bad.append(f"superblock says {sb['free_blocks']} blocks, {sb['free_inodes']} inodes free; "
                   f"the descriptors say {free_b_total[0]}, {free_i_total[0]}")
    dirs_seen = {}
    for ino in reach:
        try:
            if v.inode(ino)["type"] == T_DIR:
                g = (ino - 1) // sb["ipg"]
                dirs_seen[g] = dirs_seen.get(g, 0) + 1
        except C2fsError:
            pass
    for g, cnt in dirs_by_group.items():
        if cnt != dirs_seen.get(g, 0):
            bad.append(f"group {g}: descriptor says {cnt} directories, {dirs_seen.get(g, 0)} found")
    for ino, cnt in nlinks.items():
        try:
            if v.inode(ino)["nlink"] != cnt:
                bad.append(f"inode {ino}: {cnt} names, says {v.inode(ino)['nlink']}")
        except C2fsError:
            pass
    if reach != used_inodes - {1}:
        bad.append(f"inode bitmap: {len(used_inodes - {1} - reach)} marked but unreachable, "
                   f"{len(reach - used_inodes)} reachable but free")
    for g in range(sb["groups"]):
        try:
            gd = v.gd(g)
        except C2fsError:
            continue
        bm, gs = v.block(gd["bb"]), lay.group_start(g)
        for i in range(lay.group_blocks(g)):
            on = bool(bm[i // 8] >> (i % 8) & 1)
            if on != (gs + i in owned):
                bad.append(f"block {gs + i}: bitmap says {'used' if on else 'free'}")
                break
    return bad


# ---- the command line ----
def open_volume(path, part, write=False, size=None, block=512):
    if not os.path.exists(path):
        if not write or not size:
            sys.exit(f"c2fs: {path}: no such image")
        with open(path, "wb") as f:
            f.truncate(size)
    f = open(path, "r+b" if write else "rb")
    total = os.path.getsize(path)
    if part is None:
        return f, 0, total // BS
    sys.path.insert(0, HERE)
    import mkdisk
    _, _, _, _, parts = mkdisk.read_table(path, block)
    for slot, t, first, last, name in parts:
        if slot == part:
            return f, first * block, (last - first + 1) * block // BS
    sys.exit(f"c2fs: {path}: no partition {part}")


def main():
    ap = argparse.ArgumentParser(description="Make, read and check c2fs volumes.")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("mkfs", "ls", "get", "info", "fsck"):
        p = sub.add_parser(name)
        p.add_argument("image")
        p.add_argument("--part", type=int)
        p.add_argument("--block", type=int, choices=(512, 4096), default=512, help="the disk's block size (for --part)")
        if name == "mkfs":
            p.add_argument("--from", dest="src", required=True)
            p.add_argument("--fold", action="store_true")
            p.add_argument("--label", default="")
            p.add_argument("--seed", type=int)
            p.add_argument("--size")
            p.add_argument("--keep-owners", action="store_true")
        if name in ("ls", "get"):
            p.add_argument("path", nargs="?" if name == "ls" else None, default="/")
        if name == "get":
            p.add_argument("out")
    a = ap.parse_args()
    if a.cmd == "mkfs":
        size = None
        if a.size:
            sys.path.insert(0, HERE)
            import mkdisk
            size = mkdisk.size(a.size)
        f, base, L = open_volume(a.image, a.part, write=True, size=size, block=a.block)
        root = tree_from_dir(a.src, a.keep_owners, warn=lambda m: print(m, file=sys.stderr))
        w = mkfs_tree(f, base, L, root, label=a.label.encode(), fold=a.fold, seed=a.seed)
        f.close()
        print(f"c2fs: {a.image}: {L} blocks, {w.lay.groups} group(s), {w.next_ino - 2} files")
        return
    f, base, L = open_volume(a.image, a.part, block=a.block)
    try:
        v = Volume(f, base, L, allow_journal=a.cmd in ("info", "fsck"))
        if a.cmd == "info":
            sb = v.sb
            print(f"c2fs volume {sb['uuid'].hex()} label {sb['label'].decode(errors='replace')!r}: {sb['L']} blocks, "
                  f"{sb['groups']} group(s), {sb['inodes']} inodes, journal {sb['jlen']} blocks, "
                  f"{sb['free_blocks']} blocks and {sb['free_inodes']} inodes free"
                  + (" (from the backup superblock)" if v.used_backup else "")
                  + ("; the journal has records to replay" if sb["jtail"] != sb["jhead"] else ""))
        elif a.cmd == "ls":
            n = v.lookup(a.path)
            rows = v.entries(n) if n["type"] == T_DIR else [(a.path.encode(), n["ino"], n["type"])]
            for name, ino, t in rows:
                c = v.inode(ino)
                kind = {T_FILE: "-", T_DIR: "d", T_LINK: "l"}[c["type"]]
                extra = f" -> {v.readlink(c).decode(errors='replace')}" if c["type"] == T_LINK else ""
                print(f"{kind}{c['mode']:04o} {c['size']:>12} {name.decode(errors='replace')}{extra}")
        elif a.cmd == "get":
            n = v.lookup(a.path)
            if n["type"] != T_FILE:
                sys.exit(f"c2fs: {a.path}: not a file")
            with open(a.out, "wb") as o:
                o.write(v.read_file(n))
        elif a.cmd == "fsck":
            bad = fsck(v)
            for b in bad:
                print("c2fs: fsck:", b)
            print(f"c2fs: fsck: {'clean' if not bad else str(len(bad)) + ' problem(s)'}")
            sys.exit(1 if bad else 0)
    except C2fsError as e:
        sys.exit(f"c2fs: {e}")


if __name__ == "__main__":
    main()
