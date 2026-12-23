# c2fs on-disk format, version 1

The specification of C2O's own file system (disk lane, decision 027).
Both the kernel's reader and writer (`kernel/fs/c2fs/`) and the host tool
(`tools/c2fs.py`) are written from this page and nothing else, so each
checks the other. It is our own design: an ext2-like shape (groups with
bitmaps and inode tables) with extents, B+tree directories, per-directory
case folding, a CRC-32C on every piece of metadata, and a journal area for
crash safety (the journal's record format is added in D5; until then the
area must be empty).

All integers are **little-endian**. "u16/u32/u64" are unsigned, "i64"
signed. Offsets are in bytes from the start of the structure. Reserved
fields are written as zero and ignored on read.

## 1. Blocks and the volume

- The **block size is 4096 bytes**. Block `n` starts at byte `n x 4096` of
  the partition (or of the image, for a volume without a partition table).
- `L` = the number of whole blocks. **A volume fills its partition** (or
  image): L is the partition's whole 4096-byte blocks, so the backup
  superblock is always in the partition's last block. The smallest volume
  is 512 blocks (2 MiB); the largest 2^44 blocks (64 PiB: block numbers
  use 48 bits in extents, which is plenty).

| Blocks | What |
|---|---|
| 0 | Zero. Never used (room for a boot record or a foreign signature). |
| 1 | The superblock. |
| 2 .. 2+G-1 | The group descriptor table (G blocks, section 4). |
| J .. J+jlen-1 | The journal (section 8); J = 2+G. |
| groups | From `group0_start` = J+jlen to L-2: the groups (section 4). |
| L-1 | The backup superblock. |

**The layout follows from L alone**, by this procedure (integer
division; both implementations do exactly this, and a reader recomputes it
and refuses a superblock that says otherwise):

```
jlen   = min(max(L / 64, 256), 8192, L / 4)
for G = 1, 2, 3, ...:                      (the smallest G that fits)
    group0 = 2 + G + jlen
    n      = L - 1 - group0                 (blocks group0 .. L-2)
    bpg    = min(n, 32768)                  (blocks per group)
    ipg    = min(max(bpg / 4 / 16 x 16, 16), 32768)
    T      = ipg / 16                       (inode table blocks per group)
    groups = n / bpg
    if n % bpg >= 2 + T + 1: groups += 1    (a shorter last group, if its metadata and one data block fit)
    if (groups + 63) / 64 <= G: stop
```

A volume is valid only if the procedure stops with `group0 + 1 < L` and
`bpg >= 2 + T + 1`. Whether a G fits only turns from no to yes as G grows
(more descriptor blocks leave fewer groups), so an implementation may
binary-search G instead of counting up: the answer is the same (2^44
blocks need about 8.4 million descriptor blocks).

Blocks of the data area past the last group (a remainder too short to be
a group) are never used.

## 2. Checksums

Every checksummed object uses **CRC-32C** (Castagnoli, reflected
polynomial 0x82F63B78, initial value 0xFFFFFFFF, final XOR 0xFFFFFFFF;
`crc32c(b"123456789")` = 0xE3069283) over:

1. the volume's 16-byte UUID, then
2. the object's number as a u64 (a block's number, an inode's number, a
   group's number), then
3. the object's bytes with its own checksum field read as zero.

So a block written to the wrong place, or an inode copied to another
slot, fails its check. Each structure below says its number and length.

## 3. The superblock (block 1; backup in block L-1)

The first 512 bytes; the rest of the block is zero. Checksum over the 512
bytes, number = the block it is in (1 or L-1).

| Off | Type | Field |
|---|---|---|
| 0 | u32 | magic `0x53463243` ("C2FS" read as bytes) |
| 4 | u32 | version: 1 |
| 8 | u64 | compat features (unknown bits: ignore) |
| 16 | u64 | read-only-compat features (unknown bits: mount read-only only) |
| 24 | u64 | incompat features (unknown bits: refuse) |
| 32 | u32 | block size: 4096 |
| 36 | u32 | inode size: 256 |
| 40 | u64 | L, blocks in the volume |
| 48 | u64 | inodes in the volume (groups x inodes per group) |
| 56 | u32 | blocks per group (the last group may have fewer) |
| 60 | u32 | inodes per group (a multiple of 16, at most 32,768) |
| 64 | u32 | groups |
| 68 | u32 | G, group descriptor table blocks |
| 72 | u64 | journal start J |
| 80 | u32 | journal blocks jlen |
| 84 | u32 | fold version: 1 = decision 024's rule (Unicode 17.0) |
| 88 | u64 | root directory inode: 2 |
| 96 | u64 | orphan list head (inode number, 0 = none; section 7) |
| 104 | u32 | state: bit 0 CLEAN (unmounted cleanly), bit 1 ERRORS (a check failed while mounted) |
| 108 | u32 | mount count |
| 112 | u64 | journal: the next transaction's sequence number |
| 120 | u64 | journal: tail (block offset in the journal of the oldest live record) |
| 128 | u64 | journal: head (block offset where the next record goes); tail = head means empty |
| 136 | u8[16] | UUID |
| 152 | u8[16] | name-hash key (random, section 6) |
| 168 | u8[32] | label, UTF-8, NUL-padded |
| 200 | i64 | created (ns since 1970 UTC) |
| 208 | i64 | last mounted (ns) |
| 216 | i64 | last written (ns) |
| 224 | u64 | free blocks (a hint; the group descriptors are the truth) |
| 232 | u64 | free inodes (a hint) |
| 240 | u64 | group 0's first block (group0_start) |
| 248 .. 507 | | reserved |
| 508 | u32 | checksum |

Features in version 1: incompat bit 0 `JOURNAL` (always set: the journal
area exists) and incompat bit 1 `RECOVER` (section 8: set while the
volume is mounted read-write, and so still set after a crash; the journal
may hold transactions to replay). No others. A reader that can't replay
the journal refuses a volume with `RECOVER` set, as it refuses any unknown
incompat bit.

**Which superblock:** the primary if its magic, version and checksum are
right and its sizes are the layout's; else the backup (in the partition's
last block). A primary that is valid but asks for features the reader
lacks (unknown incompat bits, another fold version) is **refused**, never
passed over for an older backup. A reader that used the backup says so.

## 4. Groups

The data area from `group0_start` to L-2 is cut into groups of *blocks
per group* blocks (32,768 unless the volume is smaller); the last group
takes the rest when that is at least 2+T+1 blocks (section 1's
procedure). Group `g` starts at `group0_start + g x blocks_per_group`.

Each group begins with its own metadata:

| Block in the group | What |
|---|---|
| 0 | block bitmap: bit i (byte i/8, bit i%8, least significant first) = block `group_start + i` in use |
| 1 | inode bitmap: bit i = inode `g x inodes_per_group + i + 1` in use |
| 2 .. 2+T-1 | inode table, T = inodes_per_group / 16 blocks |
| the rest | data and tree blocks |

The block bitmap marks the group's own metadata blocks as used, and every
bit past the group's last block as used too. Inode bitmap bits past the
group's last inode are zero. Blocks outside every group
(0 .. group0_start-1 and L-1) are in no bitmap and never allocated.

Inodes per group: one per 16 KiB (blocks per group / 4), rounded down to
a multiple of 16, at least 16 and at most 32,768 (section 1).

**Group descriptor** (64 bytes; 64 per block; descriptor g at byte
`(g % 64) x 64` of table block `g / 64`). Checksum over the 64 bytes,
number = g.

| Off | Type | Field |
|---|---|---|
| 0 | u64 | block bitmap block |
| 8 | u64 | inode bitmap block |
| 16 | u64 | inode table's first block |
| 24 | u32 | blocks in this group |
| 28 | u32 | free blocks |
| 32 | u32 | free inodes |
| 36 | u32 | directories |
| 40 | u32 | block bitmap checksum (CRC over its 4096 bytes, number = its block) |
| 44 | u32 | inode bitmap checksum (the same) |
| 48 .. 59 | | reserved |
| 60 | u32 | checksum |

Unused table space after the last descriptor is zero.

## 5. Inodes

Inode numbers start at 1; inode `n` is entry `(n-1) % inodes_per_group`
of group `(n-1) / inodes_per_group`'s table, 16 per block, 256 bytes
each. Inode 1 is reserved (never used); **inode 2 is the root
directory**. A free inode (bitmap bit clear) is all zero. Checksum over
the 256 bytes, number = n.

| Off | Type | Field |
|---|---|---|
| 0 | u32 | magic `0x4E493243` ("C2IN") |
| 4 | u32 | checksum |
| 8 | u64 | inode number (this one) |
| 16 | u32 | generation |
| 20 | u16 | type: 1 file, 2 directory, 6 symbolic link (C2O_T_*) |
| 22 | u16 | mode: permission bits, 07777 |
| 24 | u32 | uid |
| 28 | u32 | gid |
| 32 | u32 | flags (below) |
| 36 | u32 | links (names pointing here; a directory counts its own name only) |
| 40 | u64 | size: a file's bytes; a directory's number of entries; a link's target length |
| 48 | u64 | blocks it holds (data and tree blocks), in 4096-byte blocks |
| 56 | i64 | access time (ns since 1970 UTC) |
| 64 | i64 | modify time |
| 72 | i64 | change time |
| 80 | i64 | birth time |
| 88 | u64 | extended attributes block (0 in version 1) |
| 96 | u64 | next on the orphan list (section 7) |
| 104 .. 255 | 152 bytes | the data area (below) |

**Flags:** the C2O attribute flags in bits 0-3 (`READONLY` 1, `HIDDEN` 2,
`SYSTEM` 4, `ARCHIVE` 8, as in `c2o_abi.h`); `APPEND` 0x100 (writes only
at the end; `C2O_ATTR_APPEND`, 0x10, in calls); `IMMUTABLE` 0x200; `FOLD` 0x1000 (a directory whose names
fold, section 6; new subdirectories inherit it); `INLINE` 0x2000 (a link
whose target is in the data area).

**The data area:**
- *File:* an extent root (section 5.1).
- *Directory:* `u64 root block` (0: empty), `u16 depth` (0: the root is a
  leaf), `u16 reserved`, `u32 reserved`, `u64 entries`, `u64 parent` (the
  inode of the directory naming it; the root's is 2, itself); the rest
  zero. A directory has exactly one name (`links` is 1), so its parent is
  well defined; a rename moving it changes `parent`.
- *Link:* with `INLINE`, the target's bytes (at most 152); without, an
  extent root whose one block holds the target (at most 4095 bytes).

### 5.1 Extents

An **extent** (24 bytes): `u64 first logical block`, `u64 physical
block`, `u32 length` (blocks, 1 .. 2^31), `u32 flags` (0). It maps file
blocks `first .. first+length-1` to disk blocks `physical ..
physical+length-1`. File blocks no extent covers are holes (read as
zero). Extents never overlap and are sorted by first logical block.

**Extent root** (in the data area): `u16 magic 0x5845` ("EX"), `u16
depth`, `u16 count`, `u16 max` (6 at depth 0, 9 above), then `count`
entries: at depth 0 extents (24 bytes each, at most 6), above that index
entries (16 bytes: `u64 first logical block`, `u64 child block`, at most
9).

**Extent tree node** (a block; checksum over the 4096 bytes, number = its
block):

| Off | Type | Field |
|---|---|---|
| 0 | u32 | magic `0x4E545845` ("EXTN") |
| 4 | u32 | checksum |
| 8 | u64 | this block's number |
| 16 | u64 | owner inode |
| 24 | u16 | depth (0: a leaf) |
| 26 | u16 | count |
| 28 | u16 | max: 169 in a leaf, 254 above |
| 30 | u16 | reserved |
| 32 | | entries: extents in a leaf, index entries above |

An index entry's child covers file blocks from its first logical block up
to the next entry's; entries are sorted; a child's depth is one less than
its parent's.

## 6. Directories

A directory's entries are a B+tree keyed by **(hash, seq)**:

- **The name key** is the name's bytes in a directory without `FOLD`, and
  the folded name (decision 024's rule, `fold_name`) with `FOLD`.
- **hash** = the first 8 bytes, read as a u64 little-endian, of
  **SHA-512(name-hash key ‖ name key)**, the 16-byte key from the
  superblock first.
- **seq** tells apart names with the same hash. A new name takes **the
  smallest seq not in use for its hash** (0 if no other name has it), so
  keys stay unique and small after deletes; a name keeps its seq while it
  exists (a rename gives the new name a new key). When every seq up to
  2^32-1 is taken for one hash, creating another such name fails with
  `C2O_ENOSPC` (it cannot happen by chance: it needs 2^32 names with one
  64-bit hash).
- **A listing position is a key.** Resuming a listing from (hash, seq)
  (a 9P or Windows enumeration cookie) means "the first entry whose key is
  greater": it stays valid across creates and deletes. Entries removed
  since are not returned; entries created since appear if their keys are
  greater than the position, and not otherwise. No entry is returned twice
  in one pass.
- Names are stored exactly as created. `.` and `..` are not stored.
- In a `FOLD` directory, two names whose folded forms are equal are the
  same name.

**Directory node** (a block; checksum over the 4096 bytes, number = its block):

| Off | Type | Field |
|---|---|---|
| 0 | u32 | magic `0x4E524944` ("DIRN") |
| 4 | u32 | checksum |
| 8 | u64 | this block's number |
| 16 | u64 | owner inode |
| 24 | u16 | depth (0: a leaf) |
| 26 | u16 | count |
| 28 | u16 | leaf: where the record area starts (records run from there to 4096) |
| 30 | u16 | reserved |
| 32 | u64 | leaf: the next leaf in key order (0: the last) |
| 40 | | leaf: `count` u16 record offsets, in key order; internal: entries |

A leaf is never empty: a directory with no entries has root 0, and a
delete that empties a leaf takes the leaf out of the tree (and an
internal node left with no entries with it). Nodes are never merged; a
full node splits in two. An internal entry's key is always its child's
smallest key: changing a subtree's first key changes the separators
above it.

**A leaf record** (at its offset; records may be in any order in the
record area, the offset array gives the key order):

| Off | Type | Field |
|---|---|---|
| 0 | u64 | hash |
| 8 | u32 | seq |
| 12 | u16 | type of the inode (C2O_T_*) |
| 14 | u16 | name length (1 .. 255) |
| 16 | u64 | inode |
| 24 | | name bytes |

The offset array and the records must not overlap, no two records
overlap, and every record lies inside the block (so the records' sizes,
24 + name length each, add up to at most 4096 - start, and a leaf holds
at most 150 records). Keys strictly increase along the offset array, and from
one leaf to the next.

**An internal entry** (24 bytes, from offset 40, `count` of them, at most
169): `u64 hash`, `u32 seq`, `u32 reserved`, `u64 child`. Child i holds
the keys from entry i's key up to entry i+1's (the first entry's key is
the smallest in its subtree).

**Lookup:** compute the hash; descend to the leaf where (hash, 0) would
go; scan records with that hash (following `next` while the hash stays
the same), comparing names (folded in a `FOLD` directory).
**Listing:** the leaves in order through `next`.

## 7. The orphan list

A file (or an empty directory) whose last name is removed while it is
still open keeps its inode and blocks until the last close. While it
waits, `links` is 0 and it is on the **orphan list**: the superblock's
head, then each inode's `next on the orphan list` (0 ends it). Putting an
inode on the list and taking it off happen in the same transaction as the
change that caused them (the superblock block is journaled like any other
metadata block). The list has a second use: a file being
shrunk by more than one transaction is on it (with its `links` unchanged
and its new, smaller size already set) until the last of its blocks past
the size is freed.

A read-write mount, after replaying the journal, walks the list: an
inode in use with `links` 0 is freed (its blocks, its tree, the inode
itself); an inode in use with `links` above 0 loses every block past its
size (an extent that crosses the size is shortened) and leaves the list.
A list entry that is a free inode ends the walk (a list read from an
older superblock copy may name inodes freed since: fsck reports what that
leaks). The walk stops after `inodes` steps. Blocks of a file past its
size are allowed (fsck doesn't count them as wrong).

## 8. The journal area

Blocks `J .. J+jlen-1`, used as a log of 4096-byte journal blocks at
offsets `0 .. jlen-1`. Every change to metadata (superblock, group
descriptors, bitmaps, inode table blocks, extent and directory nodes) is
made in a **transaction**; file data is not journaled. A transaction is
written to the log, made durable, and only then may its blocks be
written to their home places ("checkpoint").

**A transaction** in the log, starting at an offset:
1. one or more groups of a **descriptor block** and the copies it lists:

   | Off | Type | Field |
   |---|---|---|
   | 0 | u32 | magic `0x444A3243` ("C2JD") |
   | 4 | u32 | checksum (section 2 over the 4096 bytes, number = the transaction's sequence number) |
   | 8 | u64 | sequence number |
   | 16 | u32 | count: tags in this block, 1 .. 508 |
   | 20 .. 31 | | reserved |
   | 32 | u64[count] | tags: the home block of each copy, in order |

   followed by `count` blocks: the full 4096-byte contents each home block
   gets, in tag order;
2. a **commit block**:

   | Off | Type | Field |
   |---|---|---|
   | 0 | u32 | magic `0x434A3243` ("C2JC") |
   | 4 | u32 | checksum (section 2 over the 4096 bytes, number = the sequence number) |
   | 8 | u64 | sequence number |
   | 16 | u32 | blocks: the transaction's log blocks before this one |
   | 20 | u32 | body checksum: CRC-32C over the UUID, the sequence number as a u64, and those blocks' 4096 bytes each, in log order |
   | 24 .. 4095 | | zero |

A home block is 1 (the superblock), a descriptor table block, or a block
of a group (bitmaps, inode table, or a tree node in the data area); never
block 0, the backup superblock, or the journal. A home block may appear
more than once in a transaction; the last copy wins.

**Superblock fields:** `tail` is the offset of the oldest transaction
not yet checkpointed and `seq` its sequence number (when nothing is
waiting, `seq` is the next transaction's number and `tail` where it will
go); `head` is the offset after the last transaction the superblock knows
of. A writer in version 1 uses the log linearly: after each checkpoint it
sets `tail` = `head` = 0, and starts a checkpoint whenever the next
transaction would not fit before offset `jlen`. Sequence numbers only
grow, across checkpoints too, so a transaction left from before a
checkpoint never has the number replay expects.

**Writing a transaction** (ordered mode):
1. every file data block newly allocated in it, and its descriptor and
   copy blocks, are written; then a **flush**;
2. its commit block is written; then a **flush**. The transaction is
   durable.
3. Its metadata blocks may now be written home (in any order, at any
   time); before that, never.
4. A block a transaction frees is not reused for file data while the log
   still holds a copy of it (until a checkpoint): replay would otherwise
   write old metadata over the new data.

**Checkpoint:** every transaction is durable; every block they changed
is written home; a **flush**; then the superblock with `tail` = `head` =
0 and `seq` = the next number, and the backup superblock (the same
fields); a **flush**.

**Replay** (a read-write mount with `RECOVER` set, or a reader that
replays into memory): from offset `tail`, expecting sequence number
`seq`: read a descriptor (valid magic, checksum, sequence number, count
1 .. 508, every tag a home block as above), its copies, then either
another descriptor with the same sequence number or the commit (valid
magic, checksum, sequence number, `blocks` equal to what was read, body
checksum right). A valid transaction's copies are written home; the next
one is expected right after its commit with sequence number + 1. The
first transaction that isn't valid, or would pass offset `jlen`, ends
replay; it and everything after it are ignored (it never committed).
Then a flush, and the superblock as after a checkpoint. A replayed
superblock copy brings back the orphan head and the free-count hints of
its time; its `seq`, `tail` and `head` are replaced by replay's own.

`RECOVER` is set (in both superblocks, then a flush) before a volume's
first transaction after a read-write mount, and cleared after the
checkpoint of a clean unmount.

## 9. What a reader checks

Before trusting anything:
- the superblock (magic, version, checksum, block and inode size, L not
  past the partition, sizes and positions consistent: groups x blocks per
  group covers the data area, G covers the groups, the journal inside the
  volume and before group 0, unknown incompat features refused);
- each group descriptor it reads (checksum; bitmap and table blocks
  inside the group);
- each inode it reads (magic, checksum, its own number, a known type, size
  and blocks consistent with its type);
- each tree node it reads (magic, checksum, its own block number, its
  owner, a depth one less than its parent's, count within max, keys in
  order, entries pointing inside the volume and at blocks a group's data
  area holds; a leaf's offsets and records inside the block);
- each extent (inside the volume, in a group's data area, not wrapping).

A failed check is `C2O_EIO` for that operation and marks the volume
`ERRORS` the next time it is written; the reader never follows a pointer
it hasn't checked. A read-write mount that finds a check failing during
replay or the orphan walk mounts read-only instead.
