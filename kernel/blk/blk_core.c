/* Block devices, the pure rules (disk lane D1, decision 027): how a buffer
 * is cut into request segments, and which bytes a raw read or write of a
 * device file may touch. Host-tested by tests/host/test_vblk.c. Our own code. */
#include "blk.h"
#include "c2o_abi.h"

int blk_segments(uint64_t phys, uint64_t len, uint32_t max, struct blkseg *s, int cap) {
    if (!len || !max || cap <= 0) return -1;
    int n = 0;
    while (len) {
        if (n == cap) return -1;
        uint64_t room = 4096 - (phys & 4095);      /* never cross a page */
        uint64_t take = len < room ? len : room;
        if (take > max) take = max;
        s[n].phys = phys;
        s[n].len = (uint32_t)take;
        n++;
        phys += take;
        len -= take;
    }
    return n;
}

int blk_clamp(const struct blkdev *d, int write, uint64_t off, uint64_t len, uint64_t *n) {
    *n = 0;
    uint64_t bs = d->block_size;
    if (off % bs || len % bs) return C2O_EINVAL;
    if (write && d->ro) return C2O_EROFS;
    uint64_t size = d->sectors * 512;
    if (off >= size) return write && len ? C2O_ENOSPC : 0;
    *n = len < size - off ? len : size - off;
    return 0;
}

long blk_devctl_check(const struct blkdev *d, uint32_t op, uint64_t len, struct c2o_blk_info *info, size_t *out_len) {
    *out_len = 0;
    switch (op) {
    case C2O_DEVCTL_BLK_INFO: {
        if (len != sizeof *info) return C2O_EINVAL;
        struct c2o_blk_info i = { 0 };
        i.bytes = d->sectors * 512;
        i.block_size = d->block_size;
        i.max_io = d->max_sectors * 512;
        i.flags = (d->ro ? C2O_BLK_RDONLY : 0) | (d->writeback ? C2O_BLK_WRITEBACK : 0);
        i.index = d->index;
        if (d->parent) {
            i.part = d->part;
            i.start = d->start;
            for (int k = 0; k < 16; k++) i.type[k] = d->type[k];
        }
        static const char nm[] = "virtio-blk";
        for (unsigned k = 0; k < sizeof nm; k++) i.name[k] = nm[k];
        *info = i;
        *out_len = sizeof *info;
        return 0;
    }
    case C2O_DEVCTL_BLK_FLUSH:
        return len ? C2O_EINVAL : 0;
    default:
        return C2O_ENOSYS;
    }
}

uint64_t blk_chunk(const struct blkdev *d, uint64_t phys, uint64_t want) {
    /* blk_segments cuts greedily, so a prefix of the buffer uses the same
     * first segments: add up the first max_segs of them. */
    uint64_t bytes = 0, p = phys, cap = d->max_sectors * 512ull;
    if (want < cap / 512) cap = want * 512;
    for (uint32_t i = 0; i < d->max_segs && bytes < cap; i++) {
        uint64_t room = 4096 - (p & 4095);
        uint64_t take = room < d->max_seg_bytes ? room : d->max_seg_bytes;
        bytes += take;
        p += take;
    }
    if (bytes > cap) bytes = cap;
    bytes -= bytes % d->block_size;
    return bytes / 512;
}
