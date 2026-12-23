/* Block devices in the kernel (disk lane D1, decision 027): the list of
 * devices, synchronous I/O on kernel buffers split into requests the
 * device takes, and the raw device files /dev/vd0, /dev/vd1... (whole
 * blocks, through a 64 KiB bounce buffer per device, positioned I/O
 * without the VFS lock, devctl BLK_INFO/BLK_FLUSH). The rules are in
 * blk_core.c (host-tested). Our own code. */
#include "blk.h"
#include "c2o_abi.h"
#include "gpt.h"
#include "kernel.h"
#include "kfmt.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "pmm.h"
#include "vfs.h"
#include "vm.h"

#define BLK_MAX 32                       /* disks and partitions */
#define BOUNCE_ORDER 4                   /* 64 KiB = C2O_IO_MAX */
#define BOUNCE_BYTES (PAGE_SIZE << BOUNCE_ORDER)

struct bnode {
    struct vnode v;                      /* first: the vnode's address is the node's */
    struct blkdev *d;
    struct kmutex lock;                  /* the bounce buffer, opens */
    uint64_t bounce;                     /* physical, made on first use, freed at the last close */
    unsigned bounce_order;
    uint32_t opens;                      /* open files on it */
    int claimed;                         /* D6: a file system is on it */
};
static struct bnode nodes[BLK_MAX];
static int nblk;
static struct kmutex claim_lock = KMUTEX_INIT("blk claims");   /* claimed, opens' changes; before a node's lock */

/* D6: a and b share sectors (the same device, or a disk and its partition). */
static int overlap(const struct blkdev *a, const struct blkdev *b) {
    return a == b || a->parent == b || b->parent == a;
}
/* Something sharing d's sectors is claimed (or, with opened, open at all). */
static int taken(const struct blkdev *d, int opened) {
    for (int i = 0; i < nblk; i++)
        if (overlap(nodes[i].d, d) && (nodes[i].claimed || (opened && nodes[i].opens))) return 1;
    return 0;
}

int blk_claim(struct blkdev *d) {
    kmutex_lock(&claim_lock);
    int r = taken(d, 1) ? C2O_EBUSY : 0;
    for (int i = 0; i < nblk && !r; i++)
        if (nodes[i].d == d) nodes[i].claimed = 1;
    kmutex_unlock(&claim_lock);
    return r;
}

void blk_unclaim(struct blkdev *d) {
    kmutex_lock(&claim_lock);
    for (int i = 0; i < nblk; i++)
        if (nodes[i].d == d) nodes[i].claimed = 0;
    kmutex_unlock(&claim_lock);
}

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
    kmutex_lock(&b->lock);
    if (!b->bounce) {
        /* 64 KiB if memory allows, else one page (calls come back short). */
        b->bounce_order = BOUNCE_ORDER;
        if (!(b->bounce = pmm_alloc(BOUNCE_ORDER))) b->bounce = pmm_alloc(b->bounce_order = 0);
        if (!b->bounce) {
            kmutex_unlock(&b->lock);
            return C2O_ENOMEM;
        }
    }
    uint64_t cap = PAGE_SIZE << b->bounce_order;
    if (n > cap) n = cap - cap % b->d->block_size;
    void *k = (void *)(uintptr_t)phys_to_virt(b->bounce);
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

/* The bounce buffer lives while files are open (32 devices x 64 KiB would
 * otherwise sit there for nothing). */
static int dev_open(struct vnode *v, unsigned flags) {
    struct bnode *b = node_of(v);
    kmutex_lock(&claim_lock);
    if ((flags & C2O_O_WRITE) && taken(b->d, 0)) {         /* D6: not under a mounted file system */
        kmutex_unlock(&claim_lock);
        return C2O_EBUSY;
    }
    kmutex_lock(&b->lock);
    b->opens++;
    kmutex_unlock(&b->lock);
    kmutex_unlock(&claim_lock);
    return 0;
}

static void dev_close(struct vnode *v) {
    struct bnode *b = node_of(v);
    kmutex_lock(&claim_lock);
    kmutex_lock(&b->lock);
    if (b->opens && !--b->opens && b->bounce) {
        pmm_free(b->bounce, b->bounce_order);
        b->bounce = 0;
    }
    kmutex_unlock(&b->lock);
    kmutex_unlock(&claim_lock);
}

struct blkdev *blk_of_vnode(struct vnode *v) {
    for (int i = 0; i < nblk; i++)
        if (&nodes[i].v == v) return nodes[i].d;
    return 0;
}

static const struct vnode_ops blk_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_POSITIONED,
    .read = dev_read,
    .write = dev_write,
    .stat = dev_stat,
    .statx = dev_statx,
    .devctl = dev_devctl,
    .open = dev_open,
    .close = dev_close,
};

int blk_register(struct blkdev *d) {
    if (nblk >= BLK_MAX) return C2O_ENOSPC;
    struct bnode *b = &nodes[nblk];
    b->bounce = 0;
    b->d = d;
    b->v.ops = &blk_ops;
    b->v.refs = 1;
    b->v.type = C2O_T_DEV;
    b->v.priv = C2O_PRIV_RAW_DISK;           /* U1: under every file system's permissions */
    b->lock = (struct kmutex)KMUTEX_INIT("blkdev");
    d->index = d->parent ? d->parent->index : (uint32_t)nblk;   /* N of /dev/vdN, for partitions too */
    int r = devfs_add(0, d->name, &b->v);
    if (r) return r;
    nblk++;
    return 0;
}

/* ---- D2: GPT partitions ---- */
/* A partition's requests go to its disk, moved by its start. */
static int part_submit(struct blkdev *d, int op, uint64_t sector, const struct blkseg *s, int nseg) {
    return d->parent->submit(d->parent, op, op == BLK_FLUSH ? 0 : sector + d->start, s, nseg);
}

static int scan_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    struct blkdev *d = ctx;
    uint64_t per = d->block_size / 512;
    return blk_read(d, lba * per, buf, (uint64_t)count * per);
}

#define SCAN_ORDER 5                     /* 128 KiB: GPT_ARRAY_MAX and a block */
#define PARTS_PER_DISK 16                /* devices made per disk: /dev has room for 32 nodes in all */

int blk_scan_partitions(struct blkdev *d) {
    if (d->parent) return 0;
    uint64_t pa = pmm_alloc(SCAN_ORDER);
    struct gpt_info *gi = kmalloc(sizeof *gi);
    int r;
    if (!pa || !gi) {
        r = C2O_ENOMEM;
        kprintf("c2o: disk: %s: no memory to read its partition table\n", d->name);
        goto out;
    }
    r = gpt_read(scan_read, d, d->block_size, d->sectors / (d->block_size / 512),
                 (uint8_t *)(uintptr_t)phys_to_virt(pa), gi);
    if (r == C2O_ENOENT) {
        r = 0;                           /* a blank disk, or not GPT: just the whole disk */
        goto out;
    }
    if (r) {
        kprintf("c2o: disk: %s: its partition table is damaged (both copies; %d): only the whole disk is used\n",
                d->name, r);
        goto out;
    }
    kprintf("c2o: disk: %s: GPT, %u partition%s%s\n", d->name, gi->nparts, gi->nparts == 1 ? "" : "s",
            gi->from == GPT_FROM_BACKUP ? ", from the backup copy (the primary is damaged)"
            : !gi->backup_ok           ? " (the backup copy is damaged)"
                                       : "");
    uint64_t per = d->block_size / 512;
    int added = 0;
    for (uint32_t i = 0; i < gi->nparts; i++) {
        const struct gpt_part *p = &gi->part[i];
        if (added == PARTS_PER_DISK) {
            kprintf("c2o: disk: %s: %u more partition%s not shown (at most %d per disk)\n", d->name,
                    gi->nparts - i, gi->nparts - i == 1 ? "" : "s", PARTS_PER_DISK);
            break;
        }
        struct blkdev *q = kmalloc(sizeof *q);
        if (!q) break;
        memset(q, 0, sizeof *q);
        ksnprintf(q->name, sizeof q->name, "%sp%u", d->name, p->slot);
        q->sectors = (p->last - p->first + 1) * per;
        q->block_size = d->block_size;
        q->max_sectors = d->max_sectors;
        q->max_seg_bytes = d->max_seg_bytes;
        q->max_segs = d->max_segs;
        q->ro = d->ro;
        q->writeback = d->writeback;
        q->submit = part_submit;
        q->parent = d;
        q->start = p->first * per;
        q->part = p->slot;
        memcpy(q->type, p->type, 16);
        if (blk_register(q)) {
            kprintf("c2o: disk: no room for %s\n", q->name);
            kfree(q);
            break;
        }
        uint64_t kib = q->sectors / 2;
        int mib = kib >= 10240 || (kib >= 1024 && kib % 1024 == 0);
        kprintf("c2o: disk: /dev/%s: %s \"%s\", %lu %s\n", q->name, gpt_type_name(p->type), p->name,
                (unsigned long)(mib ? kib >> 10 : kib), mib ? "MiB" : "KiB");
        added++;
    }
    r = added;
out:
    if (pa) pmm_free(pa, SCAN_ORDER);
    kfree(gi);
    return r;
}
