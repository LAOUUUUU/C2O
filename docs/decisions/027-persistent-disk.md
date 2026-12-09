# 027: The persistent disk

**Date:** 2026-12-03 · **Status:** accepted (Lao approved the plan
2026-12-03; built milestone by milestone, D1 first)

Plan: [research/persistent-disk/RESEARCH.md](../../research/persistent-disk/RESEARCH.md).
Module page: [docs/modules/disk.md](../modules/disk.md). Builds on
[015](015-display-input-virtio.md) (the virtio core), [024](024-vfs-time-random.md)
(the VFS and the fold rule) and [025](025-devices-for-one-program.md)
(device files and `devctl`). The disk layout comes from the system-services
plan (`research/system-services/RESEARCH.md` §3.1, P8).

## Decision
- **Layers.** virtio-blk driver → block devices (`struct blkdev`, whole
  disks and GPT partitions) → a buffer cache → file systems (c2fs, a 9P
  client, later exFAT) under the VFS. Every piece of pure logic (request
  encoding, completion checks, GPT, cache policy, c2fs structures, the
  journal, 9P messages) lives in files the host tests compile under
  ASan/UBSan.
- **virtio-blk** (VIRTIO 1.3 §5.2): one request queue; three or more
  descriptors per request (16-byte header, data segments, status byte);
  features `BLK_SIZE`, `SEG_MAX`, `SIZE_MAX`, `RO`, `FLUSH`, `CONFIG_WCE`
  (read only); legacy and modern MMIO. A device that breaks the rules
  (bad status, wrong length, a broken ring) fails the request with
  `C2O_EIO` and the device is marked dead: no retries. The driver only
  talks to the virtio core, so `virtio-blk-pci` works once the PCI
  transport (G-utm) lands.
- **Durability is explicit.** A completed write is durable only after a
  completed `FLUSH` (we negotiate `FLUSH` and assume a write-back cache).
  Every layer above says where it flushes. Boot tests never use QEMU's
  `cache=unsafe`.
- **Block devices are files.** `/dev/vd0`, `/dev/vd1`... (and `/dev/vd0p1`...
  from D2), mode 0600, reads and writes at 512-byte-aligned offsets and
  lengths (others `C2O_EINVAL`), `C2O_EROFS` on read-only devices.
  `devctl` ops `0x03xx`: `C2O_DEVCTL_BLK_INFO` 0x0301 (size, block size,
  read-only, cache mode, max request) and `C2O_DEVCTL_BLK_FLUSH` 0x0302.
- **GPT type GUIDs for C2O** (random v4, fixed here):
  | Partition | Type GUID |
  |---|---|
  | `c2o-bootctl` | `F359ADB1-9FAC-4743-9815-453774FE5426` |
  | `c2o-sys-a`, `c2o-sys-b` | `A045FE7E-6317-45DC-A8CC-B9427C4F83B8` |
  | `c2o-data` | `11D6E0B3-CBDD-4C7D-B5B4-703C578CD5D8` |
  | `c2o-xfer` (exFAT exchange) | Microsoft basic data `EBD0A0A2-B9E5-4433-87C0-68B6B72699C7`, so the Mac mounts it |
- **c2fs** (D4-D5): ext2-shaped, a checksummed redo journal with ordered
  data, extents, B+tree directories with case folding per directory
  (the frozen fold rule of 024), CRC32C on every metadata block. Crash
  semantics as in the plan: the last committed transaction survives,
  ordered data makes "write new, then rename" safe, `fsync` returns after
  commit and flush.
- **Files in and out:** `tools/mkdisk.py` and `tools/c2fs.py` on the host,
  a 9P2000.L client at `/host` (D7, right after D1), an exFAT exchange
  partition at `/xfer` (D8, after a licence read).
- **Numbers** (confirmed by the coordinator 2026-12-03): calls 72
  `fsync`, 73 `sync`, 74 `mount`, 75 `umount`, 76 `link` (each added in
  the milestone that uses it); lock ranks 38 block cache (nothing that
  allocates under it: kmalloc is 35) and 36 9P tag table; statfs kinds
  `C2O_FSK_C2FS` 3, `C2O_FSK_9P` 4, `C2O_FSK_EXFAT` 5; boot tests
  `c2o.test=disk-*`.

## Why
- Journal over copy-on-write (Lao, 2026-12-03): each structure can be
  written and tested on its own, recovery is one replay loop, and the
  update plan does not need snapshots.
- Folding per directory (Lao): one `/data` holds a case-sensitive Unix
  tree and folding Windows and Mac trees.
- 512-byte alignment on raw devices keeps the device files a thin layer
  over the driver; the cache (D3) is where partial blocks are handled.

## D5 as built (2026-12-09)
- The writer is single-threaded behind one lock per volume; the journal
  logs whole metadata blocks (no deltas), linear from the log's start,
  checkpointed when half full. Freed blocks wait for the next checkpoint
  before reuse. `fsync` commits the whole volume. A change reserves its
  space first, so only a device error can stop one midway, and that
  turns the volume read-only.
- Crash semantics as decided: after a power cut the volume holds exactly
  the last transaction whose commit block reached the disk; anything
  `fsync` or `sync` returned for is in it; ordered data makes "write new,
  then rename" safe. Tested on the host (1,000 crash sequences with
  kept, lost and torn writes) and at boot (20 power cuts).
- Opus review (2026-12-09), fixed: records in a directory leaf must not
  overlap (a crafted leaf of 400 overlapping records overran the
  writer's 200-entry table); directory buffers are made at mount, and
  any operation that fails after changing something fails the volume, so
  half a rename or link is never committed; a smaller size goes on the
  orphan list in the same transaction; `fsync` after a failure returns
  EIO; a journal block that can't be read during replay refuses the
  mount instead of ending the log there. The tests added for it found
  one more: old bytes could show past a file's size after a crash once
  the file grew, so growing now zeroes the old last block and drops
  blocks mapped past the size.

## D6 as built (2026-12-09)
- `/data` is mounted by the kernel before init, from the first `c2o-data`
  partition or the one `c2o.data=` names (`none` for none). Packs keep
  their files under `/data/packs` (`/packs` is a link), and each verified
  `.c2pack` is kept in `/data/packs/.store` with the serials in
  `.serials`; at boot every stored pack is installed again through the
  same checks (signature, payload, serial, dependencies), so a file
  changed on the disk while C2O was off is rewritten from the signed
  pack. The store itself is only as safe as the disk (no encryption
  yet).
- The mount table keeps fixed slots: a slot's index is the device number
  in every open file and `stat`, so unmount leaves a hole instead of
  moving other mounts. The table is shown as `/dev/mounts` (text, no new
  call); `mount`/`umount` are calls 74/75, c2fs only for now.
- One file system per block device: a mounted device, its disk and its
  partitions can't be opened for writing, and an open device can't be
  mounted. Unmount needs every vnode of the mount but the root released
  (c2fs counts them), and stops the commit thread before closing.
- The working directory is a path, so it never holds a mount busy.
- Review (2026-12-09, Sonnet high), fixed: a mount is made visible only
  once its commit thread and power-off entry exist (an early umount
  could free it under them); an unmount error after the volume is
  closed is never `EBUSY` (which means "nothing done"); `/data` can't be
  unmounted while the packs live there; trees under `/data/packs` that
  no kept pack owns are removed at boot, and store files that will
  never load are set aside; `/dev/mounts` no longer takes file systems'
  locks under the VFS lock.

## Consequences
- The UTM tester preview also needs G-utm's PCIe + virtio-pci (pulled
  forward by Lao; its own milestone).
- The VFS gains unmount, per-mount sync and `link` in later milestones,
  and c2fs data I/O runs outside the VFS lock.
