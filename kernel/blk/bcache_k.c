/* The kernel's buffer caches (disk lane D3, decision 027): bcache.c over a
 * block device, 4 KiB buffers from the page allocator, the table under a
 * spinlock of rank 38 (nothing allocated under it; it wakes waiters, rank
 * 50, inside), waits on a wait queue. Our own code. */
#include "bcache.h"
#include "blk.h"
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "pmm.h"
#include "spinlock.h"
#include "thread.h"
#include "vm.h"

struct kcache {
    struct bcache c;               /* first: the cache's address is ours */
    struct spinlock lock;
    uint64_t daif;                 /* saved by the holder of lock */
    struct waitq wq;
    struct blkdev *d;
    struct bbuf *bufs;
    struct bbuf **hash;
    uint32_t nbuf;
};

static void k_lock(void *e) {
    struct kcache *k = e;
    uint64_t f = spin_lock_irqsave(&k->lock);
    k->daif = f;
}
static void k_unlock(void *e) {
    struct kcache *k = e;
    spin_unlock_irqrestore(&k->lock, k->daif);
}
static uint32_t k_seq(void *e) { return waitq_seq(&((struct kcache *)e)->wq); }
static void k_wait(void *e, uint32_t s) { waitq_wait(&((struct kcache *)e)->wq, s); }
static void k_wake(void *e) { waitq_wake_all(&((struct kcache *)e)->wq); }

/* Block numbers past the device would wrap when scaled to sectors. */
static int k_read(void *dev, uint64_t blk, void *buf) {
    struct blkdev *d = dev;
    if (blk >= d->sectors / (BCACHE_BS / 512)) return C2O_EINVAL;
    return blk_read(d, blk * (BCACHE_BS / 512), buf, BCACHE_BS / 512);
}
static int k_write(void *dev, uint64_t blk, const void *buf) {
    struct blkdev *d = dev;
    if (blk >= d->sectors / (BCACHE_BS / 512)) return C2O_EINVAL;
    return blk_write(d, blk * (BCACHE_BS / 512), buf, BCACHE_BS / 512);
}
static void k_bug(void *e, const char *what) {
    (void)e;
    panic("buffer cache: %s", what);
}
static int k_flush(void *dev) { return blk_flush(dev); }

uint32_t bcache_default_bufs(void) {
    uint64_t n = pmm_total_pages() / 32;
    return n < 64 ? 64 : n > 16384 ? 16384 : (uint32_t)n;
}

static void free_all(struct kcache *k) {
    if (k->bufs)
        for (uint32_t i = 0; i < k->nbuf; i++)
            if (k->bufs[i].data) pmm_free(virt_to_phys((uint64_t)(uintptr_t)k->bufs[i].data), 0);
    kfree(k->bufs);
    kfree(k->hash);
    kfree(k);
}

struct bcache *bcache_open(struct blkdev *d, uint32_t nbuf) {
    if (d->block_size > BCACHE_BS) return 0;
    if (!nbuf) nbuf = bcache_default_bufs();
    uint32_t hsize = 1;
    while (hsize < nbuf) hsize <<= 1;
    struct kcache *k = kmalloc(sizeof *k);
    if (!k) return 0;
    memset(k, 0, sizeof *k);
    k->nbuf = nbuf;
    k->d = d;
    k->lock = (struct spinlock)SPINLOCK_INIT("bcache", LOCK_RANK_BCACHE);
    k->wq = (struct waitq)WAITQ_INIT;
    k->bufs = kmalloc(nbuf * sizeof *k->bufs);
    k->hash = kmalloc(hsize * sizeof *k->hash);
    if (!k->bufs || !k->hash) {
        free_all(k);
        return 0;
    }
    memset(k->bufs, 0, nbuf * sizeof *k->bufs);
    for (uint32_t i = 0; i < nbuf; i++) {
        uint64_t pa = pmm_alloc(0);
        if (!pa) {
            free_all(k);
            return 0;
        }
        k->bufs[i].data = (uint8_t *)(uintptr_t)phys_to_virt(pa);
    }
    struct bc_ops ops = { d, k_read, k_write, k_flush, k, k_lock, k_unlock, k_seq, k_wait, k_wake, k_bug };
    if (bc_init(&k->c, ops, BCACHE_BS, nbuf, k->bufs, k->hash, hsize)) {
        free_all(k);
        return 0;
    }
    return &k->c;
}

void bcache_close(struct bcache *c) {
    if (!c) return;
    struct kcache *k = (struct kcache *)c;
    for (uint32_t i = 0; i < k->nbuf; i++)
        if (k->bufs[i].refs || (k->bufs[i].flags & BB_IO)) panic("buffer cache: closed with block %lu still in use",
                                                                   (unsigned long)k->bufs[i].blk);
    free_all(k);
}
