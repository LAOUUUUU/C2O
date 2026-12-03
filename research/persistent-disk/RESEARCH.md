# Research: Persistent disk (virtio-blk, block layer, GPT, on-disk file system, files in and out)
**Date:** 2026-12-03
**Status:** Approved by Lao 2026-12-03 with the answers under "Decisions by Lao" (journal; per-directory folding; G-utm's PCIe + virtio-pci pulled forward; an exFAT exchange partition too; D7 order left to the plan)
**Researcher:** Claude Code (coordinator's session `disk`; web research by Haiku agents, read as data and checked against the local QEMU)

## Question
How should C2O store files on a disk that survives a reboot, and how do
testers get files in and out? That covers four layers and one host tool:

1. a **virtio-blk driver** on the existing virtio core (G2);
2. a **block layer**: block devices, partitions, a small cache, flush;
3. **GPT** partitions;
4. an **on-disk file system** mounted under the VFS (K10's names, links,
   rename, metadata, case-insensitive mounts);
5. **host tooling** (`tools/mkdisk.py`) and a way for testers to get
   files in and out (a disk image the host writes, and/or a shared folder).

## Context
- Everything lives in a RAM disk today (ramfs, filled from the initfs in
  the kernel image), so nothing survives a reboot.
- **Who needs it:**
  - **Windows track KP7** (`research/windows-track/RESEARCH.md`, W5/W6):
    "registry and installed programs survive a reboot"; W5 stores the
    registry as `C2OREG1` files, *write new, then rename*. So `rename`
    must be atomic across a crash and a file written before the rename
    must not come back empty.
  - **Mac track K-e** (`research/mac-track/RESEARCH.md`, M3 and later):
    symlinks, owners/modes, times on a persistent FS; APFS/HFS+ are
    case-insensitive by default, so the Mac side wants folding
    directories. M11 (`.dmg`/`.pkg` readers) later needs extended
    attributes (decmpfs): reserved here, built later.
  - **System services P8** (`research/system-services/RESEARCH.md`
    §3.1 and P8, approved 2026-12-01) already fixes the layout and the
    contract: *"virtio-blk, GPT, a block layer with flush, raw partition
    devices (`RAW_DISK`), the on-disk file system for `/data` with
    `rename`, `fsync` (file and directory) with defined crash semantics,
    and owner, mode and append-only fields stored on disk."* Its GPT:
    `c2o-bootctl` (64 KiB, two BCB copies written with a device flush),
    `c2o-sys-a` / `c2o-sys-b` (1 GiB each, read-only system images), and
    `c2o-data` (the rest). Its tests want **a block shim that drops
    acknowledged-but-unflushed writes**. `c2o-boot` has its own polled
    virtio-blk and needs nothing from this lane.
  - **K7 packs:** `hub install` puts files under `/packs/<name>/` in
    RAM; P8/§3.6 wants them in `/data/packs`, reloaded at boot, plus the
    highest-serial table on disk.
  - **Tester preview:** testers run C2O in UTM on their Macs and try ARM64
    console `.exe` files and Mac command-line tools; they need to bring
    their own files in and take results out.

## Findings

### Internal
- **virtio core** (`kernel/include/virtio.h`, `kernel/drivers/virtio_mmio.cpp`,
  `virtio_ring.cpp`): MMIO transport, legacy (version 1, QEMU `virt`'s
  default) and modern (2-3); split rings up to 256 entries, no indirect
  descriptors, no event index; `VIRTIO_MAX_QUEUES 2`; per-device spinlock
  `LOCK_RANK_VIRTIO` 45; `virtio_add`/`virtio_get_used` with cookies and
  a "broken device" state; panic-path polled restart. `virtio_rng.cpp`
  (77 lines) is the smallest example of a driver on it. A block driver
  fits with no change to the core: one queue, three descriptors per
  request (header, data, status).
- **No PCI.** Every virtio device today is virtio-mmio. UTM attaches
  PCI devices (`research/desktop/RESEARCH.md`: G-utm = PCIe + virtio-pci
  + xHCI, *missing*). So **in UTM's default VM the disk needs G-utm's
  virtio-pci transport**; the block driver written against the virtio
  core gets `virtio-blk-pci` for free once that transport exists.
- **VFS** (`kernel/include/vfs.h`, decision 024): vnode ops already
  cover lookup/create/remove/rename/readdir/read/write/truncate/stat/
  statx/setattr/readlink/statfs/release; folding file systems fold
  names themselves (`C2O_FS_FOLD`, the frozen Unicode 17.0 fold rule in
  `kernel/lib/fold.c`). **Missing for a disk:** unmount, a per-mount
  `sync`, `fsync`/`sync` calls, hard links (`link` has no call yet),
  mount from user space, and a mount-time "what file system is this".
- **One VFS lock.** `vfs_lock` (a sleeping lock) covers *every* file
  system's tree and data. A disk file system doing I/O under it would
  stall every file operation in the system while one read waits for the
  disk. Devices avoid this with `VOPS_UNLOCKED_IO`. Plan: c2fs's data
  `read`/`write` run unlocked (c2fs's own per-file lock), metadata stays
  under `vfs_lock` in v1 and is mostly cache hits; finer locking later.
- **Numbers free** (STATUS.md registries, 2026-12-03): syscalls from
  **72**; decision **027** (026 is K11b); lock ranks: gaps 36-39, 41,
  46-49 (35 kmalloc, 40 pmm, 42 shm, 43 chan, 45 virtio, 50 sched;
  lower ranks are taken first).
- **Statfs kinds:** `C2O_FSK_RAM 1`, `C2O_FSK_DEV 2`; devctl op ranges
  `0x01xx` display, `0x02xx` input.
- **Memory:** the `small-ram` case boots in 9 MiB; the cache must be
  sized from RAM and the disk code must cost nothing without a disk.
- **Local QEMU** (Homebrew, observed 2026-12-03): `qemu-system-aarch64`
  **11.1.3**. `-device virtio-blk-device,help` lists `config-wce` (on),
  `discard`/`write-zeroes` (on), `num-queues`, `queue-size` 256,
  `logical_block_size`/`physical_block_size`, `packed` (off), `serial`,
  `event_idx`, `indirect_desc`. `virtio-9p-device` and `virtio-9p-pci`
  exist; **`vhost-user-fs` does not** (no virtiofs device in this build).
  `hdiutil`, `newfs_msdos`, `newfs_exfat` and `qemu-img` 11.1.3 are on
  the Mac; `mtools` is not.

### External
**virtio-blk** (OASIS **VIRTIO 1.3**, Committee Specification Draft 01,
6 October 2023, supersedes 1.2; no 1.4 found on 2026-12-03; block
device §5.2, PDF pp. 118-130; MMIO §4.2, pp. 75-80, `Version` register
0x2 modern, 0x1 legacy):
- Device ID **2**; one `requestq` (more with `VIRTIO_BLK_F_MQ`).
- Feature bits: `SIZE_MAX` 1, `SEG_MAX` 2, `GEOMETRY` 4, `RO` 5,
  `BLK_SIZE` 6, `FLUSH` 9, `TOPOLOGY` 10, `CONFIG_WCE` 11, `MQ` 12,
  `DISCARD` 13, `WRITE_ZEROES` 14, `LIFETIME` 15, `SECURE_ERASE` 16,
  `ZONED` 17.
- Config: `capacity` (u64, **512-byte sectors** whatever the block
  size), `size_max`, `seg_max`, geometry, `blk_size`, topology,
  `writeback` (u8, with `CONFIG_WCE`), then MQ/discard/write-zeroes
  fields.
- Request: header `{u32 type; u32 reserved; u64 sector}` (device
  reads), data, then one status byte (device writes). Types: `IN` 0,
  `OUT` 1, `FLUSH` 4, `GET_ID` 8 (20-byte serial), `DISCARD` 11,
  `WRITE_ZEROES` 13. Status: `OK` 0, `IOERR` 1, `UNSUPP` 2.
- **Durability** (§5.2.5-5.2.6): a write is *stable* when (1) neither
  `FLUSH` nor `CONFIG_WCE` was negotiated though the device offered
  `FLUSH`, (2) `CONFIG_WCE` is negotiated and `writeback` was 0 from
  submission to completion, or (3) a `FLUSH` sent after the write
  completed has itself completed. `FLUSH` without `CONFIG_WCE` → the
  driver should assume a write-back cache. A `FLUSH` has sector 0 and no
  data. After switching `writeback` to 0 the driver may not assume
  earlier writes are stable. A request past `capacity` must never be
  sent; a write on an `RO` device gets `IOERR`. We negotiate `FLUSH` and
  always flush explicitly. The spec promises nothing about atomicity
  of a multi-sector write, so a 4 KiB write may land torn at 512-byte
  sector boundaries.
- QEMU: `-drive file=disk.img,if=none,format=raw,id=d0 -device
  virtio-blk-device,drive=d0` on `virt` (mmio) or `virtio-blk-pci`.
  `cache=writeback` (default) honours guest flushes with an `fsync` on
  the host; `cache=unsafe` ignores them (tests that kill QEMU must
  **not** use it). `-global virtio-mmio.force-legacy=false` selects the
  modern transport.

**GPT** (UEFI Specification **2.11**, 21 November 2024, chapter 5 "GUID
Partition Table Disk Layout". uefi.org refused automated fetches
(403), so the layout below was cross-checked against a secondary
summary and is re-read from the spec itself at D2): protective MBR at
LBA 0 (one partition of type `0xEE` covering the disk); primary header
at LBA 1: `"EFI PART"` (0), revision `0x00010000` (8), header size 92
(12), header CRC32 (16, computed with the field zeroed), reserved (20),
MyLBA (24), AlternateLBA (32), FirstUsableLBA (40), LastUsableLBA (48),
DiskGUID (56), PartitionEntryLBA (72), NumberOfPartitionEntries (80),
SizeOfPartitionEntry (84, 128 × 2^n), PartitionEntryArrayCRC32 (88).
Backup header in the **last LBA**, its entry array just before it. The
entry array is at least **16 KiB** (128 entries of 128 bytes). Entry:
type GUID (0), unique GUID (16), StartingLBA (32), EndingLBA (40,
inclusive), attributes (48), name (56, 72 bytes UTF-16LE). CRC32 is the
IEEE 802.3 polynomial (zlib's). Rule: check the primary (signature,
CRC, MyLBA); if it is bad use the backup, and repair the bad copy only
when asked to write. GUIDs are stored mixed-endian (first three fields
little-endian). Known types: EFI System `C12A7328-F81F-11D2-BA4B-00A0C93EC93B`,
Microsoft basic data `EBD0A0A2-B9E5-4433-87C0-68B6B72699C7`. A new OS
picks its own random type GUIDs (C2O's are generated at D2 and fixed in
decision 027).

**Crash consistency** (papers and design docs only; no file-system
code was read):
- *Write-ahead metadata journaling* (ext3/ext4 jbd2 as described in
  `docs.kernel.org/filesystems/ext4/journal.html`; Prabhakaran et al.,
  USENIX ATC 2005): a transaction = descriptor + logged block copies +
  commit block; replay ignores a transaction without a valid commit.
  Metadata is written twice; one compound transaction makes one fsync
  push everyone's changes. A **checksummed commit block** lets the commit
  be written without a flush between body and commit (a torn or
  reordered commit fails its checksum); one flush is still needed before
  any in-place (checkpoint) write and at the end of fsync. *Ordered
  mode* writes file data before committing the metadata that points to
  it, which is what makes "write new, then rename" safe.
- *Copy-on-write trees with a root flip* (Rodeh, "B-trees, Shadowing,
  and Clones", ACM TOS 2008; the littlefs design doc's metadata pairs):
  no replay and cheap snapshots, but free-space management under COW
  (reference counts, deferred frees, the "wandering tree" cascade) is
  the hard part and is where these designs spend their complexity.
- *Log-structured* (Rosenblum & Ousterhout 1992; F2FS, FAST 2015): fast
  writes; the cleaner is the hard part. Not for a one-person v1.
- *What applications assume* (Pillai et al., "All File Systems Are Not
  Created Equal", OSDI 2014): rename atomicity and "fsync before rename"
  are assumed far more than file systems guarantee. We should write the
  guarantees down and test them.
- *Testing crash safety* (CrashMonkey + ACE, Mohan et al., OSDI 2018):
  record every block write and flush, rebuild the disk at every
  persistence point (and every write prefix between flushes, with
  reordering), run recovery and a checker, and compare against an
  oracle of what fsync promised. Bounded exhaustive small workloads
  found most known bugs. Verified file systems (FSCQ/DFSCQ, Yggdrasil)
  cost far more proof effort than this project can spend.

**Case-insensitive lookups:** ext4 casefold (per-directory flag, the
encoding in the superblock, the directory hash over the folded name),
APFS (names stored as typed, hashes over the folded and normalised name),
NTFS/exFAT (an up-case table on disk). Common shape: **store the name as
typed, index by a hash of the folded name, compare folded names on a
hash hit, and freeze the fold table version in the superblock.** C2O
already froze its fold rule (decision 024, Unicode 17.0).

**Getting files in and out on a Mac:**
- *virtio-9p (9P2000.L)*: QEMU's 9p server has supported macOS hosts
  since 2022 (the Darwin series, merged March 2022); local QEMU 11.1.3
  has `virtio-9p-device`. `-fsdev local,security_model=mapped-xattr|none`.
  Protocol: Plan 9's 9P2000 manual pages plus the 9P2000.L additions as
  written up in diod's `protocol.md`. UTM's QEMU backend exposes VirtFS
  via QEMU arguments; its built-in default share is SPICE WebDAV.
- *virtiofs*: needs `virtiofsd`, which is Linux-only; QEMU on macOS has
  no `vhost-user-fs`. Apple's Virtualization framework offers a virtiofs
  device (ID 26, FUSE messages), but only for UTM's Apple backend, with
  PCI devices, and FUSE has no standalone spec. **Not for now.**
- *QEMU `vvfat` (`fat:rw:`)*: bug reports of lost and zeroed writes;
  "beta, for testing". **No.**
- *A raw disk image the Mac mounts*: `hdiutil attach -imagekey
  diskimage-class=CRawDiskImage -nomount` attaches a raw image; macOS
  mounts FAT32 and exFAT read-write (to confirm by hand on the Mac at
  D2); no native ext4. UTM creates qcow2 by default, so a tester
  would need `qemu-img convert` first. exFAT's spec is public (2019) and
  its patents went to OIN; FAT32's 2000 spec carries a restrictive
  licence. Only an interchange option, never the native format.
- *UTM 5.0.9* (latest, 2026-11): disk interfaces VirtIO/NVMe/USB/SCSI
  (VirtIO SCSI on ARM64 since 5.0.9); whether a `.utm` bundle can ship a
  prebuilt image, and whether custom QEMU arguments may add
  `virtio-blk-device` on the mmio slots, is **unverified** (docs pages
  404'd): checked by hand at D1.

## Sources
| Source | URL | Key takeaway |
|---|---|---|
| OASIS VIRTIO 1.3 | https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html | Block device (§5.2): features, config, request layout, FLUSH semantics; MMIO transport (§4.2) |
| UEFI Specification 2.11 (ch. 5, GPT) | https://uefi.org/specs/UEFI/2.11/05_GUID_Partition_Table_Disk_Layout.html | Protective MBR, header and entry layouts, backup header, CRC32 rules (403 to fetchers; re-read at D2) |
| GPT summary (secondary) | https://en.wikipedia.org/wiki/GUID_Partition_Table | Offsets, 16 KiB minimum entry array, ESP and basic-data GUIDs |
| QEMU invocation (`-drive cache=`) | https://www.qemu.org/docs/master/system/invocation.html | `writeback` default honours guest flushes; `unsafe` ignores them |
| QEMU `virt` machine | https://www.qemu.org/docs/master/system/arm/virt.html | 32 virtio-mmio transports by default |
| QEMU 11.1.0 release | https://www.qemu.org/2026/08/11/qemu-11-1-0/ | Current QEMU line (local build 11.1.3) |
| QEMU 9p for Darwin hosts | https://lore.kernel.org/all/20220227223522.91937-12-wwcohen@gmail.com/ | 9p server on macOS since 2022; no proxy helper on Darwin |
| diod protocol notes | https://github.com/chaos/diod/blob/master/protocol.md | 9P2000.L message set, version string |
| virtiofsd on Darwin | https://listman.redhat.com/archives/virtio-fs/2021-April/003021.html | virtiofsd assumes Linux |
| QEMU vvfat bugs | https://gitlab.com/qemu-project/qemu/-/issues/1176 | rw vvfat loses writes |
| UTM releases | https://github.com/utmapp/UTM/releases/latest | 5.0.9; VirtIO SCSI on ARM64 |
| hdiutil man page | https://ss64.com/mac/hdiutil.html | `-imagekey diskimage-class=CRawDiskImage`, `-nomount` |
| ext4 journal (design doc) | https://docs.kernel.org/filesystems/ext4/journal.html | Transaction = descriptor + blocks + commit; checksummed commits; replay rules |
| Prabhakaran et al., ATC 2005 | https://www.usenix.org/conference/2005-usenix-annual-technical-conference/analysis-and-evolution-journaling-file-systems | Journaling modes and their costs |
| Rodeh, TOS 2008 | https://research.ibm.com/publications/b-trees-shadowing-and-clones | COW B-trees, clones; free-space cost |
| Rosenblum & Ousterhout 1992 | https://www.cs.princeton.edu/courses/archive/fall15/cos518/papers/lfs.pdf | Log-structured FS, the cleaner |
| F2FS, FAST 2015 | https://www.usenix.org/conference/fast15/technical-sessions/presentation/lee | Log-structured for flash |
| Pillai et al., OSDI 2014 | https://www.usenix.org/biblio/all-file-systems-are-not-created-equal-complexity-crafting-crash-consistent-applications | What apps assume about rename/fsync |
| Chidambaram et al., SOSP 2013 | https://pages.cs.wisc.edu/~vijayc/optfs.htm | Ordering vs durability |
| CrashMonkey/ACE, OSDI 2018 | https://www.usenix.org/conference/osdi18/presentation/mohan | The crash-testing method we copy (as a method) |
| DFSCQ, SOSP 2017 | https://6826.csail.mit.edu/2017/papers/dfscq:sosp2017.pdf | fsync specs; proof cost |
| ext4 directories (casefold) | https://docs.kernel.org/filesystems/ext4/directory.html | Hash over folded names, per-directory flag |
| APFS names | https://eclecticlight.co/2024/03/25/apfs-directories-and-names/ | Name as typed + folded hash |
| exFAT specification | https://learn.microsoft.com/windows/win32/fileio/exfat-specification | Public interchange format, limits |

## Recommendation

### 1. Layers and files
```
 user: open/read/write/fsync/sync/mount/umount        tools/mkdisk.py, tools/c2fs.py (host)
 ─────────────────────────────────────────────        ──────────────────────────────────
 VFS (vfs.c)      + umount, per-mount sync, link      writes GPT + c2fs images from a folder;
 c2fs (kernel/fs/c2fs/)   9p client (kernel/fs/9p/)    reads them back (the independent oracle)
 block cache (kernel/blk/bcache.c)
 block devices + GPT partitions (kernel/blk/blkdev.c, gpt.c)  /dev/vd0, /dev/vd0p1..
 virtio-blk (kernel/drivers/virtio_blk.cpp)  virtio-9p transport
 virtio core (existing; virtio-pci later from G-utm)
```
All pure logic (request building, GPT, cache policy, every c2fs
structure, the journal, the 9P codec) is in files with no kernel
dependencies so the host tests compile them under ASan/UBSan, like the
rest of the tree.

### 2. virtio-blk driver (D1)
- Features asked: `BLK_SIZE`, `SEG_MAX`, `SIZE_MAX`, `RO`, `FLUSH`,
  `CONFIG_WCE` (to read the cache mode), `VERSION_1` on modern devices.
  Later: `DISCARD`, `WRITE_ZEROES`, `MQ`.
- One queue; each request is three descriptors (16-byte header,
  page-aligned data from the page allocator, status byte), so a 256-entry
  queue holds 85 requests. Requests up to 64 KiB (16 pages) in v1.
- Completion by interrupt: the handler marks the request done and wakes
  its waiter (a `waitq`); callers sleep. Status `IOERR`/`UNSUPP` or a
  short length → `C2O_EIO`; a broken ring fails every request in flight
  and marks the device dead (no retry loops).
- Read-only devices (`RO`) refuse writes with `C2O_EROFS`.
- Works on legacy and modern mmio; the boot suite runs both.

### 3. Block layer (D1-D3)
- `struct blkdev`: name, 512-byte sector count, logical block size,
  read-only flag, `submit(req)` (read, write, flush) and a parent offset
  for partitions. Devices appear as `/dev/vd0` and partitions as
  `/dev/vd0p1`...: raw access for `bootctl`, `mkfs` and tests, mode 0600
  (the `RAW_DISK` privilege arrives with users, sysplan U1). devctl ops
  `0x0301 BLK_INFO` (size, block size, read-only, cache mode) and
  `0x0302 BLK_FLUSH`.
- **GPT** reader in the kernel (validation per the spec, backup when the
  primary is bad, never writes unasked); writer only in the host tool.
- **Buffer cache:** 4 KiB buffers, a hash table plus LRU, sized at
  RAM/32 (min 64 buffers, max 64 MiB; nothing allocated without a disk);
  `get`/`dirty`/`release`, **pinning** (the journal pins metadata
  buffers until their transaction is checkpointed), write-back of a list
  of buffers followed by one flush, and a sync of everything. Lock rank
  38 (allocations happen with it dropped; virtio 45 inside it).
- **The crash disk** (host, and a kernel test shim): a block device
  that records writes and flushes and can build "the disk after a crash"
  as any flushed prefix plus any subset of unflushed writes, with 4 KiB
  writes torn at 512-byte sectors. The same model backs the BCB tests the
  system-services plan asks for.

### 4. The file system: **c2fs**, ext2-shaped with a checksummed journal
**Why a journal, not copy-on-write:** both are crash-safe when tested;
the journal keeps every structure in one place, so each one (bitmaps,
inodes, extent trees, directories) is written and tested on its own,
and recovery is one replay loop. COW's hard part (free space and
reference counts under shadowing) is exactly the part one person gets
wrong, and its prize, cheap snapshots, is not needed: the update plan
already uses expand/contract instead of snapshots. COW stays an open
question for Lao (question 1).

Format (all integers little-endian, every metadata block carries a
CRC32C and its own block number, so torn and misdirected writes are
caught):
- **Superblock** at byte 4096 of the partition, a copy in each group:
  magic, version, feature flags (incompatible/read-only-compatible/
  compatible), block size 4096, block and inode counts, group size,
  journal location, UUID, label, **fold version** (1 = decision 024's
  Unicode 17.0 rule), clean/dirty flag, mount count, last commit
  sequence, CRC32C.
- **Groups** of 32,768 blocks (128 MiB): block bitmap, inode bitmap,
  inode table (one 256-byte inode per 16 KiB of disk by default).
- **Inode** (256 bytes): type, mode, uid, gid, `C2O_ATTR_*` flags plus
  append-only and immutable, nlink, size, alloc, four times in ns,
  generation, an inline extent root (4 extents) or a pointer to an extent
  tree, a short symlink target inline (up to 60 bytes, longer ones in a
  block), an xattr block pointer (reserved for M11, 0 in v1), CRC32C.
- **Extents** `{file block, disk block (48 bits), length}` in a B+tree
  (inline root, then 4 KiB nodes): multi-GiB files, sparse holes,
  64-bit sizes (files up to 2^44 bytes in v1).
- **Directories** as the same B+tree code with 64-bit keys: SipHash-2-4
  of the name (or of its folded form in a folding directory) with a
  per-filesystem key, plus a collision counter; leaves hold the name as
  typed, the inode and type. Lookups are O(log n) for 100,000+ entries
  (Windows installs and Mac frameworks make large directories).
- **Folding is per directory** (inherited by new subdirectories; the
  root's at mkfs; settable only on an empty directory). One `/data` can
  then hold a case-sensitive Unix tree and folding Windows and Mac
  trees. `statfs` reports `C2O_FS_FOLD` for a mount whose root folds.
  (Question 2.)
- **Journal** (a fixed area, default 32 MiB, min 4 MiB): redo records of
  whole metadata blocks; a transaction = descriptor blocks + block
  copies + a commit block with a CRC32C over the whole transaction and a
  sequence number. Commit order: write data blocks (ordered mode) and the
  journal body, **flush**, write commit, **flush**; checkpoint (in-place
  writes) later, then advance the journal tail in the superblock. Replay
  at mount takes the longest run of valid commits after the tail.
- **Orphan list** in the superblock for files unlinked while open (freed
  at mount after a crash).
- **Commit triggers:** every 5 seconds (a kernel thread), journal 1/4
  full, `fsync`, `sync`, unmount and power-off.

**Crash semantics (written into decision 027 and tested):**
1. After a crash the file system is exactly the state of the last
   committed transaction: never half of a `rename`, `create`, `unlink`
   or `truncate`.
2. Ordered data: a file's data written before a commit is on disk when
   that commit is (so *write new, then rename* never yields an empty or
   stale file).
3. `fsync(fd)` returns after the commit holding that file's changes and
   a device flush. `fsync` on a directory makes its entries durable.
   `sync()` commits and flushes everything.
4. Overwrites of existing file blocks are in place: after a crash a
   block holds the old or the new 4 KiB, possibly torn at 512 bytes,
   unless the program used *write new, then rename*.

**fsck:** one checker (C, also built for the host) that verifies every
invariant (bitmaps vs. reachable blocks, link counts, extents not
overlapping, B+tree order and checksums, the orphan list); `c2fs.py`
has its own independent checker. The kernel mounts read-only if replay
or the superblock check fails.

### 5. Mounts at boot
- The kernel looks for a GPT partition of type `c2o-data` on the first
  disk (or `c2o.data=vd0p4` on the command line), replays its journal and
  mounts it at `/data`; ramfs stays `/`. Packs install to `/data/packs`
  and are reloaded at boot (Request to the K7 owner); `/packs` becomes a
  link. Without a disk nothing changes (all current boot cases still
  pass).
- Power-off (`exit` from init, PSCI off) commits and flushes every
  mount first.

### 6. Files in and out
1. **`tools/mkdisk.py` + `tools/c2fs.py` (D4):** build a whole disk
   image (GPT with `c2o-bootctl`, `c2o-sys-a/b`, `c2o-data`) with `/data`
   filled from a folder on the Mac; `c2fs.py ls/get/put` read and write
   an image while the VM is off. Pure Python 3, written from our own
   format doc, so it is also the **independent oracle** for every c2fs
   test (Python writes and C reads; C writes and Python checks).
2. **virtio-9p at `/host` (D7):** a 9P2000.L client: live sharing with
   no restart, read-write. Works today with Homebrew QEMU on the Mac
   (`virtio-9p-device`, `security_model=mapped-xattr`) and in UTM
   through its QEMU arguments once G-utm brings virtio-pci
   (`virtio-9p-pci`). This is the tester's way in and out.
3. **An exFAT exchange partition** (`c2o-xfer`, Lao 2026-12-03, D8):
   a Microsoft basic data partition the Mac mounts with `hdiutil attach`
   while the VM is off, and C2O mounts at `/xfer`. Its first step is a
   licence read (Microsoft's exFAT licensing page, the OIN terms); the
   driver is written only if that read is clean, from the public spec.
   UTM images are qcow2 by default, so `c2fs.py` gets an `export` that
   writes a raw copy for the Mac.
4. **Not used:** virtiofs (no macOS host support in QEMU), `vvfat`
   (corrupts).

### 7. UTM
UTM's default devices are PCI. Until G-utm's virtio-pci lands, a disk
works under QEMU (`tools/run-mac.sh --disk`) and maybe in UTM through
custom QEMU arguments on the `virt` mmio slots (checked by hand at D1).
**The tester preview in UTM therefore needs G-utm's PCIe + virtio-pci
part too.** Lao (2026-12-03): pull that part forward. It is its own
drivers milestone (G-utm's PCIe host bridge, `interrupt-map`, INTx,
virtio-pci transport in the virtio core), not part of this lane; this
lane's driver only talks to the virtio core, so `virtio-blk-pci` and
`virtio-9p-pci` work the day the transport lands.

## Milestones
Each: host tests under ASan/UBSan, boot cases in
`tests/boot/cases.d/disk.sh` (images made by `mkdisk.py` in a temp dir;
two-boot cases reuse the same image; never `cache=unsafe`), a Sonnet
review (Opus for D5), mutation checks on a scratch copy, docs. Sizes are
honest guesses.

| # | What | First failing tests | Size |
|---|---|---|---|
| **D0** | Decision 027 (this brief as decided), numbers confirmed, C2O GPT type GUIDs generated | none (docs only) | S |
| **D1** | virtio-blk driver + `blkdev` core + `/dev/vd0` + devctl `BLK_INFO`/`BLK_FLUSH`; `run-mac.sh --disk`; `run.sh` gets `DISK=`; UTM mmio check by hand | host `test_vblk`: request encoding, status/length handling, config parsing (512-byte capacity vs block size), a fake device that breaks rules (short status, wrong length, unknown head). Boot `disk-rw`: write a pattern, flush, reboot on the same image, read it back; `disk-ro` (`readonly=on` → EROFS); `disk-none`; `disk-two`; `disk-modern` (`force-legacy=false`); `disk-1cpu`, `disk-el2`; `small-ram` with a disk | M |
| **D2** | GPT reader + partition devices `/dev/vd0pN`; `mkdisk.py` writes GPT (C2O's layout) | host `test_gpt`: known-good images from `mkdisk.py`, primary bad → backup, both bad, CRC off by one bit, entries past the disk, overlapping or out-of-range partitions, entry size not 128×2^n, 300,000 fuzzed headers; the Mac's `diskutil list` on an attached image agrees (by hand, recorded). Boot `disk-gpt`: partitions listed with the right sizes; a write past a partition's end fails | M |
| **D3** | Buffer cache + crash disk (host model and kernel shim `c2o.test=disk-crash`) | host `test_bcache`: LRU, pins, dirty write-back order, flush barrier placement, 100,000 random ops against a model with a tiny cache; `test_crashdisk`: every prefix/subset is a state the model allows; torn writes at 512 B | M |
| **D4** | c2fs format doc + `mkfs` + **read-only** mount; `c2fs.py` (mkfs, put, get, ls, fsck) | host `test_c2fs_ro`: Python-made images read by the C code (names to 255 bytes, 100,000-entry directories, folding dirs, symlinks, sparse and 4 GiB files, every bad checksum refused); 300,000 fuzzed images never crash and never read outside the partition. Boot `disk-c2fs-ro`: `/data` mounted, hashes of files match what `mkdisk.py` put in | L |
| **D5** | c2fs read-write + journal + orphans + fsck in C; calls `fsync`, `sync`, `link`; commit thread; power-off sync | host `test_c2fs_rw`: 100,000 random ops (create, write, truncate, unlink-while-open, rename incl. over existing and across folding dirs, link, symlink, setattr) against the K10 VFS model; **crash test**: for 10,000 random op sequences, every flush point and every write prefix with reordering and torn sectors → replay → fsck clean → state equals a committed state, and everything fsync'd is there; ENOSPC and journal-full; C writes / Python fsck agrees. Boot: `disk-persist` (two boots), `disk-crash` (QEMU killed mid-workload, 20 seeds, reboot, fsck clean), `disk-stress` (4 CPUs, 8 writers), `disk-full` | XL |
| **D6** | Integration: `/data` at boot from GPT, packs in `/data/packs` reloaded at boot (Request to K7's owner), `mount`/`umount`/`df`/`sync` commands, statfs kind | boot `disk-packs`: `hub install` → reboot → pack still installed and its program runs; `disk-df`; `disk-umount-busy` (EBUSY); every existing case unchanged without a disk | M |
| **D7** (right after D1) | virtio-9p client (9P2000.L) at `/host`: walk, open, read, write, create, mkdir, unlink, rename, getattr/setattr, readdir | host `test_9p`: message encode/decode against hand-made frames from the protocol text, 300,000 fuzzed replies never crash. Boot `disk-9p`: a host temp folder with a file; the guest reads it, writes a new one; the harness checks it on the Mac | M |
| **D8** | exFAT exchange partition `c2o-xfer` at `/xfer` (Lao, 2026-12-03): licence read first, then a read-write driver from Microsoft's public spec; `mkdisk.py` makes the partition with the Mac's `newfs_exfat` on an attached raw image; `c2fs.py export` (qcow2 → raw) | step 1: the licence note, Lao reads it. Host `test_exfat`: images made by `newfs_exfat` and filled by the Mac read correctly; files C2O writes read back on the Mac (by hand, recorded); up-case table and name hashes against the spec; 300,000 fuzzed images. Boot `disk-xfer`: a file put in by the Mac is read; a file written is seen by the Mac | M-L |
| D9 (later) | `DISCARD`/`WRITE_ZEROES`, readahead, several queues, xattrs (M11), finer c2fs locking | | |

**Order** (Lao left it to the plan): D0 → D1 → **D7** (the shared
folder only needs D1, so testers can move files in and out months
before c2fs is writable) → D2 → D3 → D4 → D5 → D6 → D8. D7 can also run
beside D2-D3 in a second session; it touches different files.

**Numbers to ask the coordinator for** (decision 027; nothing taken
until confirmed):
- **Syscalls 72-76:** 72 `fsync(fd, flags)` (`C2O_FSYNC_DATA` = data
  only), 73 `sync(flags 0)`, 74 `mount(source, slen, path, plen, kind,
  flags)`, 75 `umount(path, plen, flags)`, 76 `link(old, olen, new,
  nlen)`.
- **Lock ranks:** **38** block cache (pmm 40, virtio 45, sched 50
  inside), **36** 9p tag table (virtio 45 inside). c2fs and journal
  locks are sleeping `kmutex`es, ordered `vfs_lock` → c2fs inode lock →
  journal lock → (rank 38).
- **Decision:** **027**.
- **Statfs kinds:** `C2O_FSK_C2FS 3`, `C2O_FSK_9P 4`, `C2O_FSK_EXFAT 5` (D8). **devctl:**
  `0x03xx` for block devices.
- **Boot-test names:** `c2o.test=disk-*`. **No personality gate.**
- **Files outside this lane, by Request:** `kernel/fs/vfs.c` and
  `vfs.h` (umount, per-mount sync, `link`, unlocked data I/O for a
  mounted FS), `kernel/include/c2o_abi.h`, `kernel/core/syscall.c`,
  `kernel/core/main.c` (mount at boot, sync at power-off),
  `kernel/module/pack.c` (`/data/packs`), `tests/boot/run.sh` (`DISK=`
  and two-boot cases), `tools/run-mac.sh` (`--disk`).

## Test plan sketch
- [ ] `test_vblk`: a request for 8 sectors at LBA 2 encodes header, data and status descriptors with the right flags
- [ ] `test_vblk`: a device answering status 1, or writing more than one status byte, gives `EIO` and nothing else
- [ ] `test_gpt`: primary header with a bad CRC → the backup is used and reported
- [ ] `test_bcache`: a pinned dirty buffer is never written before its transaction commits
- [ ] `test_crashdisk`: dropping unflushed writes reproduces a torn BCB update that the other copy survives
- [ ] `test_c2fs_rw`: crash after the journal body but before the commit → replay ignores it, old state intact
- [ ] `test_c2fs_rw`: write new file, rename over old, crash at every point → the name holds old or new contents, never empty
- [ ] Boot `disk-rw`: data written and flushed in boot 1 is read back in boot 2
- [ ] Boot `disk-crash`: QEMU killed during a write storm, reboot, fsck clean

## Risks & unknowns
- **The global VFS lock.** Metadata I/O under `vfs_lock` serialises the
  system on a cold cache. Accepted for v1, measured at D5, fixed later.
- **Torn writes and lying caches.** The spec promises no atomicity;
  QEMU on the Mac honours flush with `fsync`, which on macOS does not
  force the drive's own cache (`F_FULLFSYNC` does). A Mac power cut can
  still lose flushed data; a guest crash or QEMU kill cannot. Documented,
  not fixable from inside the guest.
- **UTM unknowns:** whether testers can add mmio devices through QEMU
  arguments and whether a `.utm` bundle can ship our image; both checked
  by hand at D1. If not, the UTM preview waits for G-utm.
- **9p on macOS hosts:** case-insensitive APFS under a case-sensitive
  9p view, xattr-mapped owners, slow metadata. Fine for moving files,
  not for running programs from.
- **Memory:** cache plus journal buffers must not break the 9 MiB case;
  everything is allocated only when a disk is found.
- **Clean room:** the ext4 and APFS *design docs* were read for ideas
  (as allowed for papers and docs); no file-system code (Linux, BSD,
  littlefs, libfuse) is read. FUSE's only real spec is a C header, one
  more reason to skip virtiofs.
- **Size:** c2fs read-write with a journal is the largest single piece
  of the kernel so far (estimate 6-8k lines of C plus 2k of Python).

## Decisions by Lao (2026-12-03)

Answers: "journal yes rec 3 yes , 4 yes and 5 do what ever u want".

1. **Journal.** c2fs uses the checksummed redo journal.
2. **Per-directory folding** (the recommendation).
3. **Pull G-utm's PCIe + virtio-pci forward** (read as the first option of question 3; a separate drivers milestone).
4. **Yes to the exFAT exchange partition** as well as 9p and `mkdisk.py`/`c2fs.py`: milestone D8, licence read first.
5. **D7 right after D1** (the plan's call).

The questions as asked:

1. **Journal (recommended) or copy-on-write?** COW gives snapshots and
   no replay, at the cost of a harder free-space design.
2. **Folding per directory (recommended) or per volume?** Per directory
   lets one `/data` hold Unix, Windows and Mac trees.
3. **Tester preview in UTM:** pull G-utm's PCIe + virtio-pci part
   forward (needed for the disk and the desktop in UTM), or ship the
   preview as QEMU + `run-mac.sh` first?
4. **Files in and out:** 9p at `/host` plus `mkdisk.py`/`c2fs.py`
   (recommended), or also an exFAT exchange partition the Mac mounts
   (needs a licence read first)?
5. **D7 before or after D5?** 9p only needs D1, so testers could move
   files in and out before c2fs is writable.

## Next steps
- [x] Lao approves this brief (2026-12-03, with the decisions above)
- [ ] Coordinator confirms syscalls 72-76, ranks 36/38, decision 027, statfs kinds 3/4 (and 5 for exFAT), devctl range
- [ ] Coordinator puts G-utm's PCIe + virtio-pci part on the board as the next drivers milestone
- [ ] D0: decision 027 + GPT type GUIDs
- [ ] D1, D7, then D2-D6, then D8
