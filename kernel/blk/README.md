# kernel/blk/

Block devices (disk lane, decision 027, [docs/modules/disk.md](../../docs/modules/disk.md)). Our own code.

| File | What |
|---|---|
| [vblk_proto.c](vblk_proto.c) | D1, pure: the virtio-blk protocol from VIRTIO 1.3 §5.2: features, config space → geometry, request headers, status bytes. |
| [blk_core.c](blk_core.c) | D1, pure: buffer segments, sectors per request (`blk_chunk`), the raw-file rules (`blk_clamp`), devctl checks. |
| [blkdev.c](blkdev.c) | D1: the device list, `blk_read`/`blk_write`/`blk_flush`, `/dev/vdN` files; D2: GPT partitions as `/dev/vdNpM`. |
| [gpt.c](gpt.c) | D2, pure: the GPT reader (primary else backup, every field checked), GUID text, type names. |

The pure files are compiled on the host by `mk/disk.mk` (`tests/host/test_vblk.c`, `test_gpt.c`). The driver itself is `kernel/drivers/virtio_blk.cpp`.
