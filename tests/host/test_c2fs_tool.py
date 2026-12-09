#!/usr/bin/env python3
"""Host test for tools/c2fs.py's own reader and fsck (disk lane D4), on the
small volume tests/host/c2fs_fixture.py makes:
    test_c2fs_tool.py small.img
A valid superblock asking for features the tool lacks is refused (never
passed over for the backup); a volume must fill its partition; a non-empty
journal stops ls/get; WTF-8 names in a folding directory; and fsck finds
each planted problem (every change sealed again, so only fsck's own rules
can see it). Our own code."""
import io, os, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import c2fs  # noqa: E402
from c2fs import BS, C2fsError, Volume, fsck, obj_crc, crc_block  # noqa: E402

checks = failed = 0


def check(ok, what):
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
        print(f"  FAILED: {what}")


def raises(fn, what, needle=""):
    try:
        fn()
    except C2fsError as e:
        check(needle in str(e), f"{what}: {e}")
        return
    except ValueError as e:
        check(needle in str(e), f"{what}: {e}")
        return
    check(False, f"{what}: no error")


ORIG = open(sys.argv[1], "rb").read()
L = len(ORIG) // BS


def vol(img, n=L, **kw):
    return Volume(io.BytesIO(bytes(img)), 0, n, **kw)


def seal_sb(img, blk):
    d = img[blk * BS:blk * BS + 512]
    struct.pack_into("<I", img, blk * BS + 508, obj_crc(bytes(d[136:152]), blk, bytes(d), 508))


v0 = vol(ORIG)
uuid = v0.sb["uuid"]
check(fsck(v0) == [], "the fixture is clean")

# A valid primary asking for a feature we lack: refused, the backup never used.
img = bytearray(ORIG)
img[BS + 24] |= 4
seal_sb(img, 1)
raises(lambda: vol(img), "unknown incompat feature", "features")
# ...and a fold version we lack.
img = bytearray(ORIG)
struct.pack_into("<I", img, BS + 84, 2)
seal_sb(img, 1)
raises(lambda: vol(img), "fold version 2", "features")
# A primary that isn't valid: the backup.
img = bytearray(ORIG)
img[BS + 170] ^= 1
check(vol(img).used_backup, "a bad primary checksum: the backup")
img = bytearray(ORIG)
struct.pack_into("<Q", img, BS + 240, v0.sb["group0"] + 1)
seal_sb(img, 1)
check(vol(img).used_backup, "a primary whose layout is wrong: the backup")
# A volume must fill its partition.
raises(lambda: vol(ORIG + bytes(BS), L + 1), "a partition bigger than the volume", "superblock")
raises(lambda: vol(ORIG[:-BS], L - 1), "a partition smaller than the volume", "superblock")
# A journal with records: ls/get refuse, info and fsck see it.
img = bytearray(ORIG)
for blk in (1, L - 1):
    struct.pack_into("<Q", img, blk * BS + 128, 1)
    seal_sb(img, blk)
raises(lambda: vol(img), "a journal with records", "journal")
check("the journal has records to replay" in fsck(vol(img, allow_journal=True)), "fsck: the journal")

# Names: a folding directory refuses what isn't WTF-8.
raises(lambda: c2fs.fold_name(b"\xed\xa0\x80\xed\xb0\x80"), "a surrogate pair as two halves", "WTF-8")
raises(lambda: c2fs.fold_name(b"\xff"), "a byte that is never UTF-8", "WTF-8")
check(c2fs.fold_name("\ud800".encode("utf-8", "surrogatepass")) is not None, "a lone surrogate is WTF-8")


def gd_at(img, g):
    return 2 * BS + g * 64


def seal_gd(img, g):
    o = gd_at(img, g)
    struct.pack_into("<I", img, o + 60, obj_crc(uuid, g, bytes(img[o:o + 64]), 60))


# D5: the kernel's checker (c2fs_fsck, through test_c2fs_rw.bin fsck IMG)
# must find every planted problem too, and nothing on the clean fixture.
CFSCK = sys.argv[2] if len(sys.argv) > 2 else None
TMP = os.path.join(os.path.dirname(os.path.abspath(sys.argv[1])), "planted.img")


def c_fsck(img):
    with open(TMP, "wb") as f:
        f.write(bytes(img))
    p = subprocess.run([CFSCK, "fsck", TMP], capture_output=True, text=True)
    return p.returncode, p.stdout


if CFSCK:
    rc, out = c_fsck(ORIG)
    check(rc == 0, f"c2fs_fsck: the fixture is clean (got {out[:200]})")


def planted(name, change, needle):
    img = bytearray(ORIG)
    change(img)
    try:
        bad = fsck(vol(img))
    except C2fsError as e:
        bad = [str(e)]
    hit = any(needle in b for b in bad)
    check(hit, f"fsck finds {name} (got {bad[:3]})")
    if CFSCK:
        rc, out = c_fsck(img)
        check(rc != 0 and out.strip() != "", f"c2fs_fsck finds {name} (got {out[:200]!r})")


def free_count(img):
    o = gd_at(img, 0)
    struct.pack_into("<I", img, o + 28, struct.unpack_from("<I", img, o + 28)[0] + 1)
    seal_gd(img, 0)


def dirs_count(img):
    o = gd_at(img, 0)
    struct.pack_into("<I", img, o + 36, 0)
    seal_gd(img, 0)


def bitmap(img, bit, on):
    gs = v0.sb["group0"]
    if on:
        img[gs * BS + bit // 8] |= 1 << (bit % 8)
    else:
        img[gs * BS + bit // 8] &= ~(1 << (bit % 8)) & 0xFF
    o = gd_at(img, 0)
    struct.pack_into("<I", img, o + 52, crc_block(uuid, gs, bytes(img[gs * BS:(gs + 1) * BS])))
    seal_gd(img, 0)


def ibitmap_pad(img):
    gs = v0.sb["group0"]
    ipg = v0.sb["ipg"]
    img[(gs + 1) * BS + ipg // 8] |= 1 << (ipg % 8)
    o = gd_at(img, 0)
    struct.pack_into("<I", img, o + 56, crc_block(uuid, gs + 1, bytes(img[(gs + 1) * BS:(gs + 2) * BS])))
    seal_gd(img, 0)


def sb_free(img):
    for blk in (1, L - 1):
        struct.pack_into("<Q", img, blk * BS + 224, v0.sb["free_blocks"] + 1)
        seal_sb(img, blk)


def backup_label(img):
    img[(L - 1) * BS + 168] ^= 1
    seal_sb(img, L - 1)


dirn = v0.lookup("/dir")
droot, ddepth = struct.unpack_from("<QH", dirn["area"], 0)


def seal_node(img, blk):
    struct.pack_into("<I", img, blk * BS + 4, obj_crc(uuid, blk, bytes(img[blk * BS:(blk + 1) * BS]), 4))


def separator(img):
    o = droot * BS + 40 + 24 + 8                    # entry 1's seq: no longer its child's first key
    struct.pack_into("<I", img, o, 7)
    seal_node(img, droot)


def leaf_next(img):
    first = struct.unpack_from("<Q", img, droot * BS + 40 + 16)[0]
    struct.pack_into("<Q", img, first * BS + 32, 0)  # the chain ends after the first leaf
    seal_node(img, first)


def extent_into_metadata(img):
    n = v0.lookup("/hello.txt")
    g, blk, off = v0_lay.inode_place(n["ino"])
    o = blk * BS + off
    struct.pack_into("<Q", img, o + 104 + 16, v0.sb["group0"] + 2)   # into the inode table
    struct.pack_into("<I", img, o + 4, obj_crc(uuid, n["ino"], bytes(img[o:o + 256]), 4))


v0_lay = c2fs.Layout(L)
if ddepth:
    planted("a separator that isn't its child's first key", separator, "first")
    planted("a leaf chain cut short", leaf_next, "next")
planted("a descriptor's free count", free_count, "free")
planted("a descriptor's directory count", dirs_count, "directories")
planted("a used block marked free", lambda i: bitmap(i, 2 + v0_lay.itable, False), "bitmap says free")
planted("a block bitmap padding bit cleared", lambda i: bitmap(i, v0_lay.group_blocks(0), False), "past the group")
planted("an inode bitmap padding bit set", ibitmap_pad, "past the last inode")
planted("the superblock's free count", sb_free, "superblock says")
planted("a backup superblock that differs", backup_label, "backup")
planted("an extent into the inode table", extent_into_metadata, "extent")

print(f"test_c2fs_tool: {checks} checks, {failed} failed")
sys.exit(1 if failed else 0)
