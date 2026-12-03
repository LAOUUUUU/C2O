# The persistent disk (disk lane)

See [decision 027](../decisions/027-persistent-disk.md) for the why and the
plan in [research/persistent-disk/RESEARCH.md](../../research/persistent-disk/RESEARCH.md)
(milestones D0-D9). This page covers **D1**, the virtio-blk driver and
raw block devices. The shared folder `/host` (D7) has its own page,
[host-folder.md](host-folder.md). Later milestones add GPT partitions
(D2), the buffer cache (D3), c2fs (D4-D6) and the exFAT exchange
partition (D8).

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
  `disk-small-ram` (9 MiB with a disk).
- Under Apple's hypervisor on the M3 by hand: `tools/run-mac.sh --hvf
  --disk IMG` with `disk-rw`, then `disk-write` and `disk-read` across a
  reboot.
- Mutation checks: `tests/boot/disk_mutate.py`, 55 mutants: 46 caught, 5 equivalent (a second guard refuses the same thing), 3 not reachable with QEMU or today's callers, 1 timing (details in docs/state.md).

## Traps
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
- **No request timeout:** a host that stops answering (a stalled image,
  QEMU's `werror=stop`) leaves the caller waiting, and others on the same
  `/dev/vdN` queue behind its bounce buffer. A deadline that ends in the
  dead-device path is planned with the cache (D3).
- `/dev/vdN` says mode 0600, but nothing checks modes until users exist
  (sysplan U1): any program can write the raw disk today.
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
