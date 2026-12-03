/* Block devices in the kernel (disk lane D1, decision 027): the list of
 * devices, synchronous I/O on kernel buffers split into requests the
 * device takes, and the raw device files /dev/vd0, /dev/vd1... (whole
 * blocks, through a 64 KiB bounce buffer per device, positioned I/O
 * without the VFS lock, devctl BLK_INFO/BLK_FLUSH). The rules are in
 * blk_core.c (host-tested). Our own code. */
#include "blk.h"
#include "c2o_abi.h"
#include "kernel.h"
#include "kmutex.h"
#include "pmm.h"
#include "vfs.h"
#include "vm.h"

#define BLK_MAX 8
#define BOUNCE_ORDER 4                   /* 64 KiB = C2O_IO_MAX */
#define BOUNCE_BYTES (PAGE_SIZE << BOUNCE_ORDER)

struct bnode {
    struct vnode v;                      /* first: the vnode's address is the node's */
    struct blkdev *d;
    struct kmutex lock;                  /* the bounce buffer */
    uint64_t bounce;                     /* physical */
};
static struct bnode nodes[BLK_MAX];
static int nblk;

int blk_count(void) { return nblk; }
struct blkdev *blk_get(int i) { return i >= 0 && i < nblk ? nodes[i].d : 0; }

/* One run of contiguous physical memory, cut into requests. */
static int run_io(struct blkdev *d, int op, uint64_t sector, uint64_t phys, uint64_t nsect) {
    if (!nsect) return 0;
    if (sector >= d->sectors || nsect > d->sectors - sector) return C2O_EINVAL;
    uint64_t bs = d->block_size / 512;
    if (sector % bs || nsect % bs) return C2O_EINVAL;
    while (nsect) {
        uint64_t k = blk_chunk(d, phys, nsect);
        if (!k) return C2O_EINVAL;               /* a buffer that can't carry one block */
        struct blkseg s[VBLK_MAX_SEGS];
        int n = blk_segments(phys, k * 512, d->max_seg_bytes, s, VBLK_MAX_SEGS);
        if (n < 0) return C2O_EINVAL;
        int r = d->submit(d, op, sector, s, n);
        if (r) return r;
        sector += k;
        phys += k * 512;
        nsect -= k;
    }
    return 0;
}

/* buf is in the kernel's linear map, so its physical pages are contiguous. */
int blk_read(struct blkdev *d, uint64_t sector, void *buf, uint64_t nsect) {
    return run_io(d, BLK_READ, sector, virt_to_phys((uint64_t)(uintptr_t)buf), nsect);
}

int blk_write(struct blkdev *d, uint64_t sector, const void *buf, uint64_t nsect) {
    if (d->ro) return C2O_EROFS;
    return run_io(d, BLK_WRITE, sector, virt_to_phys((uint64_t)(uintptr_t)buf), nsect);
}

int blk_flush(struct blkdev *d) {
    if (!d->writeback) return 0;
    __atomic_add_fetch(&d->flushes, 1, __ATOMIC_RELAXED);
    return d->submit(d, BLK_FLUSH, 0, 0, 0);
}

/* ---- /dev/vdN ---- */
static struct bnode *node_of(struct vnode *v) { return (struct bnode *)v; }

/* One call moves at most the bounce buffer (the VFS hands out at most
 * C2O_IO_MAX = 64 KiB anyway; more comes back short). */
static long dev_io(struct vnode *v, int write, uint64_t off, const struct iobuf *io, size_t len) {
    struct bnode *b = node_of(v);
    uint64_t n;
    if (len > BOUNCE_BYTES) len = BOUNCE_BYTES;
    int r = blk_clamp(b->d, write, off, len, &n);
    if (r || !n) return r;
    void *k = (void *)(uintptr_t)phys_to_virt(b->bounce);
    kmutex_lock(&b->lock);
    if (write) {
        r = io_in(io, 0, k, n) ? C2O_EFAULT : blk_write(b->d, off / 512, k, n / 512);
    } else {
        r = blk_read(b->d, off / 512, k, n / 512);
        if (!r && io_out(io, 0, k, n)) r = C2O_EFAULT;
    }
    kmutex_unlock(&b->lock);
    return r ? r : (long)n;
}

static long dev_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) { return dev_io(v, 0, off, io, n); }
static long dev_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) { return dev_io(v, 1, off, io, n); }

static void dev_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = C2O_T_DEV;
    st->nlink = 1;
    st->size = node_of(v)->d->sectors * 512;
    st->ino = devfs_ino(v);
}

static void dev_statx(struct vnode *v, struct c2o_statx *st) {
    st->type = C2O_T_DEV;
    st->mode = 0600;
    st->nlink = 1;
    st->size = node_of(v)->d->sectors * 512;
    st->ino = devfs_ino(v);
}

static long dev_devctl(struct vnode *v, uint32_t op, const struct iobuf *io, uint64_t len) {
    struct bnode *b = node_of(v);
    struct c2o_blk_info info;
    size_t out;
    long r = blk_devctl_check(b->d, op, len, &info, &out);
    if (r) return r;
    if (op == C2O_DEVCTL_BLK_FLUSH) return blk_flush(b->d);
    if (out && io_out(io, 0, &info, out)) return C2O_EFAULT;
    return 0;
}

static const struct vnode_ops blk_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_POSITIONED,
    .read = dev_read,
    .write = dev_write,
    .stat = dev_stat,
    .statx = dev_statx,
    .devctl = dev_devctl,
};

int blk_register(struct blkdev *d) {
    if (nblk >= BLK_MAX) return C2O_ENOSPC;
    struct bnode *b = &nodes[nblk];
    b->bounce = pmm_alloc(BOUNCE_ORDER);
    if (!b->bounce) return C2O_ENOMEM;
    b->d = d;
    b->v.ops = &blk_ops;
    b->v.refs = 1;
    b->v.type = C2O_T_DEV;
    b->lock = (struct kmutex)KMUTEX_INIT("blkdev");
    d->index = (uint32_t)nblk;
    int r = devfs_add(0, d->name, &b->v);
    if (r) {
        pmm_free(b->bounce, BOUNCE_ORDER);
        b->bounce = 0;
        return r;
    }
    nblk++;
    return 0;
}
