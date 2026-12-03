/* The buffer cache (disk lane D3, decision 027, docs/modules/disk.md):
 * blocks of one device held in memory, found by number, reused least
 * recently used first. File systems read and change blocks here and say
 * when they may reach the disk: a dirty block goes out when it is evicted
 * or synced (only when nobody holds it: a holder may be half-way through
 * changing it), or when its holder writes it by name; a pinned block (the
 * journal's metadata, waiting for its commit) never goes out by eviction
 * or sync. Hold buffers briefly; pin what must wait. Nothing is durable
 * until a flush: bc_sync and bc_write_list flush after writing.
 *
 * Pure: the device, the lock and the sleeping come from bc_ops, so the
 * host tests run it against the crash disk. The table is changed only
 * under the lock; device I/O runs without it, with the buffer marked
 * BB_IO so nobody else touches it meanwhile. Our own code. */
#ifndef C2O_BCACHE_H
#define C2O_BCACHE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct bc_ops {
    void *dev;
    int (*read)(void *dev, uint64_t blk, void *buf);         /* one block: 0 or an error */
    int (*write)(void *dev, uint64_t blk, const void *buf);
    int (*flush)(void *dev);
    void *env;
    void (*lock)(void *env);
    void (*unlock)(void *env);
    uint32_t (*seq)(void *env);                               /* taken under the lock, before waiting */
    void (*wait)(void *env, uint32_t seq);                    /* sleep (lock not held) until wake after seq */
    void (*wake)(void *env);
    void (*bug)(void *env, const char *what);                 /* a caller broke the rules (the kernel panics) */
};

#define BB_VALID 1      /* data holds the block */
#define BB_DIRTY 2      /* data is newer than the disk */
#define BB_IO 4         /* being read or written: wait */

struct bbuf {
    uint64_t blk;
    uint8_t *data;      /* bs bytes, set by the owner before bc_init */
    uint32_t refs;      /* holders (bc_get .. bc_put) */
    uint32_t pins;      /* while > 0, never written by eviction or sync */
    uint32_t flags;
    int err;            /* the last read failed: the buffer holds nothing */
    uint32_t mark;      /* the user's: zeroed whenever data is loaded or marked dirty (c2fs notes what it checked) */
    struct bbuf *hnext; /* hash chain */
    struct bbuf *prev, *next;   /* LRU: least recently released first */
    int hashed;
};

struct bcache {
    struct bc_ops ops;
    uint32_t bs, nbuf, hsize;
    struct bbuf *bufs;
    struct bbuf **hash;
    struct bbuf lru;    /* sentinel */
    uint64_t hits, misses, reads, writes, flushes, evictions;
};

/* bufs[nbuf] with data set; hash[hsize] (a power of two) zeroed. 0 or -1. */
int bc_init(struct bcache *c, struct bc_ops ops, uint32_t bs, uint32_t nbuf, struct bbuf *bufs, struct bbuf **hash,
            uint32_t hsize);
/* Block blk, held: 0 and *out; fill = 1 reads it from the device if not
 * cached, fill = 0 promises to overwrite all of it (no read). A read
 * error is returned (and nothing is cached). When every buffer is held,
 * it waits for one to be put; C2O_EAGAIN only if every buffer is pinned
 * (or held and pinned): waiting couldn't help. A caller holding many
 * buffers while others do the same can wait for ever: hold few. */
int bc_get(struct bcache *c, uint64_t blk, int fill, struct bbuf **out);
void bc_put(struct bcache *c, struct bbuf *b);
/* b is held: its data changed. */
void bc_dirty(struct bcache *c, struct bbuf *b);
void bc_pin(struct bcache *c, struct bbuf *b);
void bc_unpin(struct bcache *c, struct bbuf *b);
/* Write these held, dirty buffers (pinned or not: the caller's choice), in
 * order, then flush if asked. 0 or the first error (those not written stay dirty). */
int bc_write_list(struct bcache *c, struct bbuf *const *list, int n, int flush);
/* Write every dirty buffer that is neither pinned nor held, then flush: 0
 * or the first error. */
int bc_sync(struct bcache *c);
/* Dirty buffers (pinned ones too), for tests and the commit thread. */
uint32_t bc_dirty_count(struct bcache *c);

#ifdef C2O_KERNEL
/* ---- the kernel's caches (blk/bcache_k.c) ---- */
#define BCACHE_BS 4096
struct blkdev;
/* A cache of 4 KiB blocks over d (nbuf 0: sized from RAM, 1/32 of it,
 * 64 to 16,384 buffers). 0 if out of memory. */
struct bcache *bcache_open(struct blkdev *d, uint32_t nbuf);
/* Nobody may hold a buffer; dirty ones are dropped (sync first). */
void bcache_close(struct bcache *c);
uint32_t bcache_default_bufs(void);
#endif

#ifdef __cplusplus
}
#endif
#endif
