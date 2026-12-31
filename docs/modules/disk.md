# The persistent disk (disk lane)

See [decision 027](../decisions/027-persistent-disk.md) for the why and the
plan in [research/persistent-disk/RESEARCH.md](../../research/persistent-disk/RESEARCH.md)
(milestones D0-D9). This page covers **D1**, the virtio-blk driver and
raw block devices, **D2**, GPT partitions and `tools/mkdisk.py`, and
**D3**, the buffer cache, the crash disk and request timeouts, and **D4**,
c2fs read-only, **D5**, c2fs read-write with the journal, and **D6**,
`/data` at boot, packs kept on it, and `mount`/`umount`/`df`/`sync`. The
shared folder `/host` (D7) has its own page, [host-folder.md](host-folder.md);
c2fs's on-disk format is [c2fs-format.md](c2fs-format.md). The exFAT
exchange partition (D8) comes later.

## What D1 gives
- Every virtio block device QEMU (or Apple's hypervisor through QEMU)
  offers becomes `/dev/vd0`, `/dev/vd1`... at boot, with a boot line:
  ```
  c2o: disk: /dev/vd0: virtio-blk (legacy), 64 MiB, 512-byte blocks, write-back cache, flush, 64 KiB per request
  ```
- Kernel code reads and writes it with `blk_read`/`blk_write`/`blk_flush`
  (`kernel/include/blk.h`).
- Programs read and write it like a file: `open("/dev/vd0")`, `seek`,
  `read`/`write` of **whole blocks** at block-aligned offsets, `fstatx`
  (size, mode 0600), and `devctl` (call 64):
  | Op | Argument | Result |
  |---|---|---|
  | `C2O_DEVCTL_BLK_INFO` 0x0301 | out: `struct c2o_blk_info` (bytes, block size, max request, `C2O_BLK_RDONLY`/`WRITEBACK`, index, driver name) | 0 |
  | `C2O_DEVCTL_BLK_FLUSH` 0x0302 | none (len 0) | 0 once every completed write is durable |
- Opened with `C2O_O_APPEND`, every write goes to the end of the device,
  so it is `C2O_ENOSPC` (D7 made appends whole for every unlocked file).
- One `read` call returns at most 28 KiB (whole blocks: loop for more);
  a `write` moves everything it is given. Threads and processes sharing
  one open file get ranges of their own (the offset is reserved before
  the I/O).
- Rules: offsets and lengths not whole blocks → `C2O_EINVAL`; reads stop
  at the end (0 at or past it); a write starting at the end →
  `C2O_ENOSPC`, one running past it is cut short; writes on a read-only
  disk → `C2O_EROFS`; a request the device fails → `C2O_EIO` (new error,
  -32).
- **Durability:** a completed write may sit in QEMU's (the host's) cache;
  only a completed flush makes it durable. Nothing in D1 flushes for you.

## What D2 gives
- Every disk's GPT is read at boot; each used entry becomes
  `/dev/vd0p<slot>` (the slot is the entry's number, so an empty slot
  leaves a gap), with the same file rules and `devctl` as a whole disk.
  `C2O_DEVCTL_BLK_INFO` says `part` (the slot), `start` (its first sector
  on the disk) and `type` (its type GUID); all 0 for a whole disk.
  ```
  c2o: disk: vd0: GPT, 5 partitions
  c2o: disk: /dev/vd0p4: c2o-data "c2o-data", 16 MiB
  ```
- **Which copy:** the primary (LBA 1) if it is valid, else the backup (the
  last LBA), and the boot line says so. Valid means: the signature,
  revision 1.x, a header of 92 bytes up to a block, its CRC-32 (with the
  CRC field counted as zero), MyLBA where it was found, AlternateLBA on
  the disk, the usable range between the headers, entries of 128 x 2^n
  bytes (at most 4 KiB, the array at most 64 KiB) placed after LBA 1 and
  clear of the usable range and of the header, the array's CRC, and every
  used entry inside the usable range, not reversed and not overlapping
  another. A copy that can't be read counts as a bad copy (a bad sector at
  LBA 1 doesn't lose the partitions); when both copies are valid but
  differ, the primary's table is used, all of it. A table with both
  copies bad is reported and ignored (the whole disk stays usable); a
  disk with no "EFI PART" anywhere is just a disk. Nothing is ever
  written to a table.
- At most **16 partitions per disk** become devices (`/dev` has room for
  32 nodes in all); the boot line says how many more there were. Names
  are shown with control characters as `?`, so a table can't write its
  own lines on the console.
- **Partitions are windows** on their disk: requests are checked against
  the partition's own size and then moved by its start. A read-only disk's
  partitions are read-only.
- **`tools/mkdisk.py`** makes images (sparse: only the tables take space):
  `--size 4G` gives C2O's layout (`c2o-bootctl` 64 KiB, `c2o-sys-a` and
  `-b` 1 GiB each, `c2o-data` the rest), `--layout test` a small one
  (also `c2o-xfer`, a basic-data partition the Mac can mount), `--part
  NAME:TYPE:SIZE` anything else, `--seed N` repeatable GUIDs, and
  `--list IMG` prints a table (its own reader, checking both copies),
  `--block 4096` for disks of 4 KiB logical blocks. Partitions start on
  1 MiB boundaries.
- C2O's type GUIDs are in decision 027 and `gpt.h`.
- **The layout is checked by observation both ways** (uefi.org refuses
  automated readers): `test_gpt` reads an image macOS's `diskutil image
  create` makes, and macOS's `diskutil list` reads an image `mkdisk.py`
  makes (`hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount
  IMG`, done by hand on 2026-12-03: all five partitions with their type
  GUIDs).

## What D3 gives
- **The buffer cache** (`bcache.h`): 4 KiB blocks of one device in memory,
  found by number, reused least recently used first; `bcache_open(dev, n)`
  (n 0: 1/32 of RAM, 64 to 16,384 buffers). `bc_get` (with or without
  reading: a caller about to overwrite a whole block skips the read),
  `bc_put`, `bc_dirty`, `bc_pin`/`bc_unpin`, `bc_write_list` (these, in
  order, then a flush if asked), `bc_sync` (every dirty unpinned buffer,
  then a flush).
- **When a block reaches the disk:** a dirty block is written when it is
  evicted (before its buffer is reused) or synced, both only when nobody
  holds it (a holder may be half-way through changing it), or when its
  holder writes it by name; a **pinned** block (the journal's metadata
  until its commit, D5) is never written by eviction or sync, only by
  name. **Nothing is durable until a flush**: `bc_sync` and
  `bc_write_list(..., flush)` end with one. A write that fails leaves the
  block dirty (eviction then tries the next candidate); a read that fails
  caches nothing. When every buffer is held, `bc_get` waits for a put;
  only when every buffer is pinned does it say `C2O_EAGAIN` (waiting
  couldn't help). Hold buffers briefly and few at a time. A second put or
  an unpin of an unpinned buffer is a bug the kernel panics on, as is
  closing a cache still in use.
- **Locking:** one spinlock per cache (rank 38: nothing allocated under
  it) covers the table; reads and writes run without it, the buffer
  marked "in I/O" so others wait on a wait queue. A change made while a
  block is being written marks it dirty again.
- **The crash disk** (`crashdisk.h`): a block device in memory that keeps
  the image as of the last flush and the writes since, and makes any disk
  a power cut could leave: everything flushed, plus any subset of the
  rest, each write kept, lost or torn at 512-byte sectors, landing in any
  order (`cd_crash_ordered`: of two kept writes to one block, the older
  may be the one left). The host tests
  of the cache stand on it, and so will c2fs's journal tests (D5) and the
  boot-control block's. In the kernel, `crashdev_new` makes one a block
  device for the boot tests (never in `/dev`).
- **Request timeouts:** a virtio-blk request the device hasn't answered
  while it answered nothing else for 30 s gives the device up (reset,
  every request `C2O_EIO`, as for a device that breaks the protocol), so a
  stalled host can't hold callers for ever; a busy device keeps moving
  the deadline, and one last look at the used ring comes first. (The 9P
  transport already had one.) A host paused for longer (a sleeping Mac,
  a stopped QEMU) loses the disk until the next boot.

## What D4 gives
- **c2fs, read-only**: C2O's own file system, specified in
  [c2fs-format.md](c2fs-format.md) and implemented twice from that page
  alone: the kernel's reader (`kernel/fs/c2fs_read.c`, pure) and
  `tools/c2fs.py` (`mkfs` from a folder, `ls`, `get`, `info`, `fsck`). The
  kernel mounts a volume read-only at a path (`c2fs_mount_ro`, through a
  buffer cache); the boot tests mount the `c2o-data` partition at
  `/data`. Mounting at boot and writing come with D6 and D5.
- **Everything is checked before it is followed** (format section 9):
  the superblock (else the backup), every group descriptor, inode, tree
  node, record and extent. A bad one is `C2O_EIO` for the operation that
  needed it; the rest of the volume still reads. A volume whose journal
  has records to replay is refused (`C2O_EBUSY`) until D5 can replay it.
  A valid superblock asking for features we lack is refused
  (`C2O_ENOSYS`), never passed over for an older backup. A volume fills
  its partition exactly. Directory keys must keep increasing from one
  leaf to the next, so a damaged `next` chain can't loop.
- **Checked once, not on every read:** a block in the cache carries a mark
  that is cleared whenever its bytes are loaded or change; the reader
  notes there that a node's checksum and a leaf's layout were checked, so
  a cached block isn't checksummed again on every lookup.
- **Folding** is per directory (`FOLD`, inherited by new directories):
  names are stored as typed, hashed and compared in decision 024's folded
  form. `c2fs.py mkfs --fold` makes a volume whose root folds.
- `statfs` says kind `C2O_FSK_C2FS` (3), `C2O_FS_RDONLY`, and
  `C2O_FS_FOLD` when the root folds.
- Getting files in: `tools/mkdisk.py IMG --size 1G` then `tools/c2fs.py
  mkfs IMG --part 4 --from FOLDER`; out: `tools/c2fs.py get IMG --part 4
  PATH OUT` (with C2O stopped). Writing into an existing volume (`put`)
  comes with D5.

## What D5 gives
- **c2fs, read-write** (`kernel/fs/c2fs_write.c`, `c2fs_journal.c`, API
  in `include/c2fs_rw.h`): create, link, remove, rename (with
  `C2O_RENAME_NOREPLACE`), write, truncate, setattr, symlinks (short
  targets inline, long ones in a block), directories as B+trees that
  split as they grow and drop empty nodes, extents merged as they grow.
  `c2fs_mount(dev, path, 0)` mounts read-write unless the device is
  read-only; `C2FS_MOUNT_RO` (the D4 tests) still gives the reader alone.
- **The journal** (format section 8): every change is one transaction,
  committed as a descriptor, copies of the changed metadata blocks and a
  commit block with a CRC-32C over all of them. Ordered data: a file's
  data blocks reach the disk before the transaction that points at them
  commits, so "write a new file, then rename it over the old one" never
  leaves a mix. Blocks freed since the last checkpoint aren't reused
  (a crash could otherwise leave a committed file pointing at someone
  else's new data). The log is checkpointed when it gets half full and
  at unmount. A mount replays committed transactions (a torn one is
  ignored), sets the `RECOVER` bit while mounted, and finishes the orphan
  list (format section 7): a file removed while still open is freed at
  its last close, or at the next mount after a crash; a shrink that
  needed more than one transaction is completed.
- **When changes are durable:** `fsync(fd, flags)` (call 72,
  `C2O_FSYNC_DATA` is the same today) and `sync(0)` (73) commit and flush
  everything on the volume before returning; otherwise a commit thread
  per volume commits every 5 s, and a transaction that grows too large
  commits by itself. At power-off `c2fs_power_off` checkpoints every
  read-write volume and marks it clean; a volume still holding open
  removed files keeps them on the orphan list for the next mount.
- **`link(old, olen, new, nlen)`** (call 76): another name for a file
  (`C2O_EISDIR` for a directory, `C2O_EXDEV` across file systems,
  `C2O_EEXIST`, `C2O_EROFS` where the file system has no links).
  `vfs_sync` syncs every mounted file system that has `fsync`.
- **Errors stay local:** a full volume gives `C2O_ENOSPC` (space is
  reserved before a change starts, so nothing is left half done); a
  device error during a change turns the volume read-only (the running
  transaction is never committed) and later changes get `C2O_EROFS`; a
  check failing during replay or the orphan walk mounts it read-only.
- **Locking:** the writer is single-threaded: `c2fs_vfs.c` holds one
  sleeping lock per volume around every call into it, reads included.
  File data moves through a 64 KiB kernel buffer, so a program's memory
  is never touched under that lock.
- **Sizes in listings:** a directory entry holds no size, so `readdir`
  reads each listed file's inode under the same lock (the open file's
  copy if there is one, so it agrees with `stat`). Directories say 0, and
  so does an inode that can't be read: the listing goes on.
- **A checker in C** (`kernel/fs/c2fs_fsck.c`, `c2fs_fsck`) mirrors
  `tools/c2fs.py fsck`; the tests run both. `tools/c2fs.py` replays a
  journal in memory for `info` and `fsck`.
- **Failures stop the volume, never half a change.** An operation that
  fails after it has changed a block (out of memory, a damaged node, a
  device error) turns the volume read-only; the running transaction is
  never committed, so the disk keeps the last whole state. `fsync` and
  `sync` then return `C2O_EIO`. A journal block that can't be read during
  replay refuses the mount.

## Native system calls added in D5 (`svc #0xC2`, number in x8)
| # | Call | Result |
|---|---|---|
| 72 | `fsync(fd, flags)` | 0 once the file's changes (on c2fs: the volume's) are on the disk; flags 0 or `C2O_FSYNC_DATA`; 0 on file systems with nothing to flush |
| 73 | `sync(flags)` | flags 0: every mounted file system's changes on the disk; the first error |
| 76 | `link(old, olen, new, nlen)` | `new` names `old`'s file (a link itself, not followed); `EISDIR`, `EXDEV`, `EEXIST`, `EROFS` |


## What D6 gives
- **`/data` at boot.** Before init starts, the kernel mounts the first
  partition of type `c2o-data` read-write at `/data` (its journal
  replayed, its orphans finished); `c2o.data=vd0p4` on the command line
  names another device, `c2o.data=none` mounts nothing. No disk: nothing
  changes (no line printed). Power-off closes it cleanly (D5).
- **Packs survive a reboot.** With `/data` writable, `/packs` is a link
  to `/data/packs`. Every pack `hub install` puts in is also kept, as
  checked, in `/data/packs/.store/<name>.c2pack`, and the highest serial
  seen for each name in `/data/packs/.serials` (both written as
  `.new` then renamed, then synced, so a crash leaves the old or the new
  one). At boot the saved packs are installed again, in passes so a pack
  comes after the packs it needs, each checked against the keys again
  and its files rewritten from the pack (a file changed on the disk
  while C2O was off is put back). `hub remove` deletes the saved pack;
  its serial stays, so an older pack stays refused after a reboot. A
  pack names its own store file: one under another name, a bad
  signature or an older serial is set aside as `<name>.refused` (logged,
  not tried again). Any other tree under `/data/packs` (a crash between
  writing files and saving the pack, files dropped on the disk) is
  removed at boot: nothing there that wasn't checked stays. An
  unreadable `.serials` is logged. While packs live on `/data`, the
  volume can't be unmounted (`C2O_EBUSY`).
- **Mounts from programs:** `mount(source, path, kind, flags)` puts a
  block device's c2fs volume on an existing directory (read-only with
  `C2O_MOUNT_RDONLY`); `umount(path)` makes its changes durable and
  takes it away. A device holds one file system at a time, and while it
  does, neither it, its disk nor its partitions can be opened for
  writing or mounted again (`C2O_EBUSY`); a device that is open can't be
  mounted. `umount` is refused (`C2O_EBUSY`) for `/`, a mount with
  another below it, or one whose files are open; `/dev` and `/host`
  can't be unmounted (`C2O_EINVAL`); an empty ramfs mount can. The
  mount's slot (its device number) stays empty until the next mount, so
  open files elsewhere keep their numbers.
- **`/dev/mounts`**: one line per mount, `PATH KIND SOURCE rw|ro`
  (`/data c2fs /dev/vd0p4 rw`); a space, tab, newline or backslash in a
  path is written `\ooo`. `rw|ro` is as mounted (a volume that fails
  later shows in `df`/`statfs`, not here): reading the table takes no
  file system's lock.
- **Commands**: `mount` (the table), `mount [-r] DEVICE DIR`, `umount
  DIR...`, `df [DIR...]` (size, used and free in KiB, use %), `sync`.

## Native system calls added in D6
| # | Call | Result |
|---|---|---|
| 74 | `mount(source, slen, path, plen, kind, flags)` | kind `C2O_FSK_C2FS` (3); flags 0 or `C2O_MOUNT_RDONLY` (1); `source` a block device (`EINVAL` if not), `path` an existing directory; `EBUSY` for a device in use; `EIO` for no valid volume |
| 75 | `umount(path, plen, flags)` | flags 0; `EINVAL` if not a mount point or not one that can go; `EBUSY` for `/`, a mount below, or files in use; else 0 (or the error closing it met: it is gone either way) |

## Files
| File | What |
|---|---|
| `kernel/include/blk.h` | The protocol constants, `struct vblk_geom`, `struct blkdev`, the pure and kernel calls. |
| `kernel/blk/vblk_proto.c` | Pure: features we ask for, the config space → geometry (capacity, block size up to 4 KiB, segment limits, write cache), request headers, status bytes. |
| `kernel/blk/blk_core.c` | Pure: `blk_segments` (cut a buffer at pages and the segment size), `blk_chunk` (how many sectors fit one request from an address), `blk_clamp` (the raw-file rules), `blk_devctl_check`. |
| `kernel/blk/blkdev.c` | The device list, `blk_read`/`write`/`flush` (requests cut by `blk_chunk`; flushes counted), `/dev/vdN` (one call moves at most the 64 KiB bounce buffer, under a kmutex). |
| `kernel/drivers/virtio_blk.cpp` | The driver: 32 request slots per disk (header + status in one DMA page), requests sleep on a wait queue until the interrupt marks them done; a device that breaks the rules is reset and fails every request. |
| `kernel/fs/vfs.c`, `include/vfs.h` | `VOPS_POSITIONED`: device I/O without the VFS lock that still uses the file offset (the range reserved under the lock first, wound back after a short call); such devices can seek. |
| `kernel/core/vmcall.c` | Positioned devices move 28 KiB pieces (one 32 KiB heap block with its header), not 4 KiB ones. |
| `kernel/drivers/virtio_mmio.cpp` | `virtio_abandon` now works on a device in use: queues taken away under the device lock, memory back only after the reset finished; the interrupt reads its handlers once. |
| `kernel/core/ktest_disk.c`, `user/disktest.c` | Boot tests. |
| `tools/run-mac.sh --disk FILE` | Boot with a raw image as a disk (repeat for more). |
| `kernel/blk/gpt.c`, `include/gpt.h` | D2, pure: the GPT reader, GUID text, type names. |
| `kernel/lib/crc32.c` | D2: CRC-32 (GPT's) and CRC-32C (for c2fs). |
| `kernel/blk/blkdev.c` | D2: `blk_scan_partitions` (partitions as devices), the bounce buffer made on first use (64 KiB, or one page when memory is short: calls come back short) and freed at the last close. |
| `tools/mkdisk.py` | D2: make and list images. |
| `kernel/blk/bcache.c`, `include/bcache.h` | D3, pure: the buffer cache. |
| `kernel/blk/bcache_k.c` | D3: the kernel's caches over block devices (pages, the rank-38 spinlock, a wait queue). |
| `kernel/blk/crashdisk.c`, `include/crashdisk.h` | D3, pure: the crash disk. |
| `kernel/blk/crashdev.c` | D3: the crash disk as a block device, for boot tests. |
| `kernel/fs/c2fs_read.c`, `include/c2fs.h` | D4, pure: the c2fs reader. |
| `kernel/fs/c2fs_vfs.c` | D4: c2fs under the VFS, read-only, over a buffer cache. |
| `tools/c2fs.py` | D4: make, read and check c2fs volumes on the host. |
| `docs/modules/c2fs-format.md` | D4: the on-disk format, the specification both sides follow. D5: the journal, the orphan list, the `RECOVER` bit. |
| `kernel/fs/c2fs_write.c`, `c2fs_journal.c`, `include/c2fs_rw.h` | D5, pure: the writer and the journal. |
| `kernel/fs/c2fs_fsck.c`, `c2fs_int.h` | D5, pure: the checker; the reader's helpers the writer shares. |
| `kernel/fs/c2fs_vfs.c` | D5: read-write mounts, the per-volume lock, the commit thread, `c2fs_power_off`, `c2fs_check`. |
| `kernel/fs/vfs.c`, `kernel/core/syscall.c` | D5: `vfs_link`, `vfs_fsync`, `vfs_sync`; calls 72-73, 76. |
| `user/c2fsrw.c` | D5: boot test program for a read-write volume. |
| `kernel/core/disk_boot.c`, `include/disk_boot.h` | D6: `c2o.data=`, `/data` at boot, the mount call. |
| `kernel/fs/vfs.c` | D6: `vfs_umount` (the `unmount` vnode op), mount slots with sources, `/dev/mounts`. |
| `kernel/fs/c2fs_vfs.c`, `ramfs.c`, `devfs.c` | D6: c2fs and ramfs unmount; devfs says its kind. |
| `kernel/blk/blkdev.c` | D6: `blk_claim` (one file system per device, no writers under it), `blk_of_vnode`. |
| `kernel/module/pack.c` | D6: `pack_boot`, the store and the serials on `/data`. |
| `user/c2o/disk.c` | D6: the commands `c2o disk`, `mount`, `umount`, `df`, `sync` ([commands.md](commands.md)). |

## How a request goes
1. `blk_read(d, sector, buf, n)` checks the range and alignment, then
   for each piece asks `blk_chunk` how many sectors fit one request from
   that address (segments split at page ends and at `size_max`, at most
   `seg_max` and 16 of them), and calls the driver.
2. The driver takes a free slot (sleeping if all 32 are busy), writes the
   16-byte header, sets the status byte to 0xff, and adds the chain
   header → data segments → status to the queue (sleeping if the queue is
   full).
3. The interrupt handler marks the slot done and wakes the queue; the
   caller reads the status byte: 0 is success, anything else (including
   a status the device never wrote) is `C2O_EIO`.
4. If the device breaks the ring rules or asks for a reset, the first
   caller to notice resets it (so it can't write into buffers after
   their owners reuse them) and every request fails from then on
   (`C2O_EIO`). The queue memory goes back to the page allocator once the
   reset has finished; a device that never finishes its reset keeps it.

## Tests
- Host `test_vblk` (527,349 checks): features, every config case (block
  sizes, capacity limits and overflow, `seg_max`, `size_max`, queue
  room, `CONFIG_WCE`/`FLUSH`/`RO`), headers (FLUSH with sector 0),
  status bytes, segments, `blk_chunk` against `blk_segments` on 100,000
  random geometries, `blk_clamp` on 200,000 random ranges against a
  model, devctl lengths and values.
- Boot (`tests/boot/cases.d/disk.sh`, 13 cases): `disk-rw` (4 CPUs, 1 CPU,
  EL2: 33 round trips of 1-1000 sectors at three buffer alignments, the
  bounds, 8 threads at once, two threads writing through one open file,
  then `disktest`), `disk-pressure` (40 threads on an 8-entry queue:
  every slot busy and the queue full), `disk-dead` (the device killed
  while 8 threads use it: each gets `C2O_EIO`, none hangs, later requests
  fail, the queue memory comes back), `disk-ioerr` (QEMU's `blkdebug`
  fails one sector's reads and another's writes: `C2O_EIO` for those,
  their neighbours and the disk keep working, the file offset stays put), `disk-modern` (version 2
  transport), `disk-4k` (4 KiB logical blocks), `disk-persist` (a pattern
  written and flushed in one boot is read by the next: two QEMU runs on
  one image, kept in one shard), `disk-ro`, `disk-two`, `disk-none`,
  `disk-small-ram` (10 MiB with a disk).
- Under Apple's hypervisor on the M3 by hand: `tools/run-mac.sh --hvf
  --disk IMG` with `disk-rw`, then `disk-write` and `disk-read` across a
  reboot.
- D2: host `test_gpt`: the CRCs against a bit-by-bit reference and the
  standard check values; GUID text both ways (and macOS's bytes); good
  tables at 512 and 4096-byte blocks, gaps, 256-byte entries; each copy
  damaged alone, both damaged, 15 header fields out of range (CRC
  recomputed so only the rule can catch them), reversed / out-of-range /
  overlapping partitions, 129 used entries; UTF-16 names with surrogates;
  the `mkdisk.py` image and the macOS image; 300,000 mutated tables that
  must never read off the disk or yield a partition outside the rules.
  Also: both copies valid but different, unreadable blocks in either
  copy, control characters and a lone surrogate in names, a fuzz at
  4096-byte blocks.
  Boot: `disk-gpt-ok` (sizes, starts, types; a partition's blocks are its
  disk's; nothing past its end; its neighbour untouched; devctl INFO),
  `disk-gpt-4k` (the same on 4 KiB logical blocks), `disk-gpt-backup`
  (primary wiped), `disk-gpt-ro`, `disk-gpt-bad`. Under Apple's hypervisor
  by hand.
- D3: host `test_crashdisk` (every subset of pending writes, torn
  sectors, restart, the two-copy record rule, 20,000 random operations
  against a model, writes landing out of order) and `test_bcache` (hits,
  misses, no read for an overwrite, LRU order, dirty eviction and a failed
  one moving on, pins, write lists in order, errors, a cache of pinned
  buffers, misuse reported, sync leaving held buffers alone, 100,000
  random operations on 8 buffers over the crash disk with crashes that
  reorder, and 8 real threads x 4,000 operations on 16 shared blocks
  through 6 buffers, with a watchdog for lost wakeups). Boot: `disk-cache` (+ `-1cpu`: 8 threads x 3,000
  operations through 32 buffers over vd0, then every block on the disk is
  the last written), `disk-crash` (a pinned block never reaches the crash
  disk; 4 threads writing and syncing, then three power cuts that lose,
  keep or tear the unflushed writes: every sector is at least as new as
  its writer's last sync), `disk-timeout` (a request the device never saw
  ends in `C2O_EIO` after 1 s, the disk given up). HVF by hand.
- D4: host `test_c2fs` on volumes `tools/c2fs.py` makes
  (`tests/host/c2fs_fixture.py`): a manifest of every file's bytes,
  directory sizes, links and lookups (`a` and `A` in a case-sensitive
  directory; other spellings in a folding one, and the ones that must not
  match), a 100,000-entry directory, a file in 2,000 pieces (a two-level
  extent tree), a 4 GiB sparse file, a 255-byte name; damage (the backup
  superblock, a bad inode, descriptor or directory node, a journal with
  records, an unknown feature); targeted damage sealed again with good
  checksums so the deeper checks are what catch it (extents into the
  bitmaps, inode table, journal or backup superblock, a wrapping extent,
  index keys out of order, node counts, owners and depths, leaf records
  outside the block, names too long, a `next` chain looping back with the
  directory claiming 2^63 blocks, a separator pointing nowhere, names
  that aren't WTF-8); 5,000 mutated volumes (most changes sealed again)
  read whole without a crash or a read off the volume, every block a
  separate allocation so ASan sees an overread; and the layout of 454
  sizes (512 blocks up to 2^44, every group-count and descriptor-block
  boundary) computed by `tools/c2fs.py` and matched by `c2fs_layout`.
  Host `test_c2fs_tool` checks the tool's own reader and `fsck` (each
  planted problem found). `c2fs.py fsck` checks the fixture and every
  image the boot cases make. Boot: `disk-c2fs-ro`, `-fold`, `-4k`
  (4 KiB logical blocks), `-backup` (the primary superblock wiped): a
  volume made from a host folder, mounted at `/data`, read whole by
  `c2fstest`, every change `C2O_EROFS`. HVF by hand. `-badino` damages
  one file's inode: it is listed with size 0 and the listing goes on.
- D5: host `test_c2fs_rw` drives the writer with random operations
  (create, mkdir, symlink, write, truncate, remove, rename, link,
  setattr, open-file holds, sync, commit, checkpoint, remounts) against
  a model of the tree on three volumes (2 MiB with 256 buffers, a
  folding 24 MiB one, a 136 MiB one), comparing everything and checking
  the volume with `c2fs_fsck` after each remount and with `tools/c2fs.py
  fsck` now and then. The crash part runs 1,000 sequences on the crash
  disk: at random points the disk is cut (unflushed writes kept, lost or
  torn), the image is mounted (replay, orphans), and the tree must equal
  one of the committed states around the cut, then check clean.
  Boot: `disk-c2fs-persist` (user `c2fsrw` changes the volume every way,
  it checks clean, power-off closes it, `c2fs.py fsck` on the host, the
  next boot finds everything), `disk-c2fs-replay` (one file synced, the
  power cut without closing; the next boot replays and finds it whole),
  `disk-c2fs-stress` (8 threads on 4 CPUs through the VFS), `disk-c2fs-full`
  (fill to `ENOSPC`, every byte back after), `disk-c2fs-crash` (20 power
  cuts on the crash disk, a copy of a 2 MiB volume: replay, whole
  files no older than their sync, orphans finished).
- D6: boot `disk-mnt-df` (`/data` mounted at boot, `/packs` a link
  to it, `/dev/mounts`, `df` and `mount` typed into the shell),
  `disk-mnt-busy` (the pack store, an open file, a mount below and a
  ramfs that isn't empty keep their mounts; a failed mount lets the
  device go; `/`, `/dev`, a file and a missing path can't
  be unmounted; a mount and unmount give every page back; the same
  device twice, its disk, an open device, raw writes under a mount, a
  partition without c2fs, a file as source or directory, a wrong kind
  or flag: each refused; read-only mounts), `disk-mnt-cmds`
  (`c2o.data=none`, then `mount`, `umount`, `mount -r`, `df`, `sync`
  typed into the shell), `disk-boot-data` (a plain boot with a disk: init
  sees `/data`), `disk-packs` (three boots on one image: two packs
  installed; both back, `pkdep` after the pack it needs, `pkdep`
  removed, and planted for the next boot: a store file under another
  pack's name, a stray tree, hostile `.serials` lines; only `pktest`
  back, the planted file set aside, the tree gone, `pkdep`'s serial
  remembered, an older `pktest` refused). Host `test_vfs_dev`:
  `/dev/mounts`'s text and size.
- Mutation checks for D6: 32 `d6-*` mutants in `tests/boot/disk_mutate.py`, 27 caught, 1 equivalent, 4 not observable (details in docs/state.md).
- Mutation checks: `tests/boot/disk_mutate.py`, 55 mutants: 46 caught, 5 equivalent (a second guard refuses the same thing), 3 not reachable with QEMU or today's callers, 1 timing (details in docs/state.md).

## Traps
- A boot test that types into the shell (`typed_init`) must not also
  get run.sh's `INPUT` (`exit` typed early ends it): set `INPUT=""`.
- **Test names are matched as substrings** of the command line
  (`c2o.test=disk-gpt` would also start for `disk-gpt-bad`): no test
  name may begin another (`disk-gpt-ok`, `disk-9p-rw`).
- QEMU's `virt` lists the **last** `-device` first in the device tree, so
  with two disks the first one on the command line is `/dev/vd1`.
- `cache=unsafe` makes QEMU drop flushes: never in tests about
  durability.
- A buffer that starts inside a page needs one more segment than the
  request's size suggests (the first piece ends at the page): requests
  are sized by `blk_chunk` from the buffer's address, not from
  `max_sectors`.
- `kfmt.h` has no `extern "C"`: include it inside one from C++.

## Not yet
- c2fs: one writer per volume (no parallel writes to different files),
  `fsync` syncs the whole volume, no `atime` updates, no quotas, no
  online check, no growing a volume; `tools/c2fs.py` has no `put`.
- `/dev/vdN` says mode 0600, but nothing checks modes until users exist
  (sysplan U1): any program can write the raw disk (except under a
  mount) and any program can mount and unmount today.
- A process's working directory is a path, not a reference: it doesn't
  keep a mount busy (after `umount` it names the directory underneath).
- The pack store and serials are as trustworthy as the disk: with C2O
  off, anyone with the image can delete them (packs are still checked
  against the keys when they come back; no disk encryption yet).
- `mount` knows c2fs only (exFAT with D8); no `remount`, no forced
  unmount.
- The serials table holds 32 names (`PACK_MAX`), removed packs
  included, and they now last across reboots: after 32 different pack
  names, installs get `C2O_ENOSPC`. Every boot rewrites each kept pack's
  files (simple, but disk wear and boot time grow with the packs).
- `disk-persist` ends both boots cleanly, so the host's page cache holds
  the data either way: it proves the guest's flush path, not that a
  flushed write survives a host power cut (macOS `fsync` doesn't force
  the drive's cache).
- Logical blocks over 4 KiB are refused (the device is skipped).
- A host-side resize of the image isn't followed (the config interrupt
  only checks for a reset).
- One request queue; no `DISCARD`/`WRITE_ZEROES`; no PCI transport (UTM's
  default VM needs G-utm's virtio-pci). Whether UTM's QEMU arguments can
  add `virtio-blk-device` on the mmio slots is not checked yet.
