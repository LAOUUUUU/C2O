/* The buffer cache (disk lane D3, decision 027; the rules are in
 * bcache.h). One lock covers the hash table, the LRU list and every
 * buffer's fields; reads and writes of a buffer run without it, with
 * BB_IO set so nobody else touches the buffer until they end (others
 * wait). A buffer is in the LRU list exactly when nobody holds it.
 * Pure (the lock and the sleeping come from bc_ops). Our own code. */
#include "bcache.h"
#include "c2o_abi.h"

static uint32_t slot(const struct bcache *c, uint64_t blk) {
    return (uint32_t)((blk * 0x9e3779b97f4a7c15ull) >> 40) & (c->hsize - 1);
}

static struct bbuf *lookup(struct bcache *c, uint64_t blk) {
    for (struct bbuf *b = c->hash[slot(c, blk)]; b; b = b->hnext)
        if (b->blk == blk) return b;
    return 0;
}

static void hash_in(struct bcache *c, struct bbuf *b) {
    uint32_t s = slot(c, b->blk);
    b->hnext = c->hash[s];
    c->hash[s] = b;
    b->hashed = 1;
}

static void hash_out(struct bcache *c, struct bbuf *b) {
    if (!b->hashed) return;
    struct bbuf **p = &c->hash[slot(c, b->blk)];
    while (*p != b) p = &(*p)->hnext;
    *p = b->hnext;
    b->hnext = 0;
    b->hashed = 0;
}

static void lru_out(struct bbuf *b) {
    b->prev->next = b->next;
    b->next->prev = b->prev;
    b->prev = b->next = 0;
}

static void lru_tail(struct bcache *c, struct bbuf *b) {   /* the most recently released */
    b->prev = c->lru.prev;
    b->next = &c->lru;
    c->lru.prev->next = b;
    c->lru.prev = b;
}

static void lru_head(struct bcache *c, struct bbuf *b) {   /* the first to go */
    b->next = c->lru.next;
    b->prev = &c->lru;
    c->lru.next->prev = b;
    c->lru.next = b;
}

int bc_init(struct bcache *c, struct bc_ops ops, uint32_t bs, uint32_t nbuf, struct bbuf *bufs, struct bbuf **hash,
            uint32_t hsize) {
    if (!nbuf || !bs || !hsize || (hsize & (hsize - 1))) return -1;
    c->ops = ops;
    c->bs = bs;
    c->nbuf = nbuf;
    c->hsize = hsize;
    c->bufs = bufs;
    c->hash = hash;
    c->hits = c->misses = c->reads = c->writes = c->flushes = c->evictions = 0;
    c->lru.prev = c->lru.next = &c->lru;
    for (uint32_t i = 0; i < hsize; i++) hash[i] = 0;
    for (uint32_t i = 0; i < nbuf; i++) {
        struct bbuf *b = &bufs[i];
        if (!b->data) return -1;
        b->blk = 0;
        b->refs = b->pins = b->flags = 0;
        b->err = 0;
        b->hnext = 0;
        b->hashed = 0;
        lru_tail(c, b);
    }
    return 0;
}

/* Under the lock: the least recently released buffer that may be reused
 * (not pinned, not in I/O), or 0. *busy says whether waiting may help:
 * a buffer is in I/O, or held but not pinned (it comes back at its put). */
static struct bbuf *victim(struct bcache *c, int *busy) {
    *busy = 0;
    for (struct bbuf *b = c->lru.next; b != &c->lru; b = b->next) {
        if (b->flags & BB_IO) {
            *busy = 1;
            continue;
        }
        if (!b->pins) return b;
    }
    for (uint32_t i = 0; i < c->nbuf && !*busy; i++)
        if (c->bufs[i].refs && !c->bufs[i].pins) *busy = 1;
    return 0;
}

static void wait_locked(struct bcache *c) {
    uint32_t s = c->ops.seq(c->ops.env);
    c->ops.unlock(c->ops.env);
    c->ops.wait(c->ops.env, s);
    c->ops.lock(c->ops.env);
}

int bc_get(struct bcache *c, uint64_t blk, int fill, struct bbuf **out) {
    *out = 0;
    uint32_t failed = 0;
    c->ops.lock(c->ops.env);
    for (;;) {
        struct bbuf *b = lookup(c, blk);
        if (b) {
            if (b->flags & BB_IO) {                       /* being read or written: wait */
                wait_locked(c);
                continue;
            }
            if (!b->refs) lru_out(b);
            b->refs++;
            c->hits++;
            c->ops.unlock(c->ops.env);
            *out = b;
            return 0;
        }
        int busy;
        struct bbuf *v = victim(c, &busy);
        if (!v) {
            if (busy) {
                wait_locked(c);
                continue;
            }
            c->ops.unlock(c->ops.env);
            return C2O_EAGAIN;                            /* every buffer pinned: waiting can't help */
        }
        if (v->flags & BB_DIRTY) {
            /* Write the victim out first; then look again (someone may
             * have cached blk meanwhile). A victim whose write fails goes
             * to the back and the next one is tried; the error comes back
             * only when every candidate failed. */
            v->flags = (v->flags & ~(uint32_t)BB_DIRTY) | BB_IO;
            c->ops.unlock(c->ops.env);
            int r = c->ops.write(c->ops.dev, v->blk, v->data);
            c->ops.lock(c->ops.env);
            v->flags &= ~(uint32_t)BB_IO;
            c->ops.wake(c->ops.env);
            if (r) {
                v->flags |= BB_DIRTY;                     /* still newer than the disk */
                if (!v->refs) {                           /* to the back: try others first */
                    lru_out(v);
                    lru_tail(c, v);
                }
                if (++failed >= c->nbuf) {
                    c->ops.unlock(c->ops.env);
                    return r;
                }
                continue;
            }
            c->writes++;
            continue;
        }
        lru_out(v);
        hash_out(c, v);
        if (v->flags & BB_VALID) c->evictions++;
        c->misses++;
        v->blk = blk;
        v->refs = 1;
        v->err = 0;
        v->mark = 0;                                      /* new bytes: nothing about them is known */
        if (!fill) {
            v->flags = BB_VALID;                          /* the caller writes all of it */
            hash_in(c, v);
            c->ops.unlock(c->ops.env);
            *out = v;
            return 0;
        }
        v->flags = BB_IO;
        hash_in(c, v);
        c->ops.unlock(c->ops.env);
        int r = c->ops.read(c->ops.dev, blk, v->data);
        c->ops.lock(c->ops.env);
        if (r) {
            hash_out(c, v);                               /* nothing cached */
            v->flags = 0;
            v->err = r;
            v->refs = 0;
            lru_head(c, v);
        } else {
            v->flags = BB_VALID;
            c->reads++;
        }
        c->ops.wake(c->ops.env);
        c->ops.unlock(c->ops.env);
        if (r) return r;
        *out = v;
        return 0;
    }
}

static void bug(struct bcache *c, const char *what) {
    if (c->ops.bug) c->ops.bug(c->ops.env, what);
}

void bc_put(struct bcache *c, struct bbuf *b) {
    c->ops.lock(c->ops.env);
    if (!b->refs) {
        c->ops.unlock(c->ops.env);
        bug(c, "bc_put of a buffer nobody holds");
        return;
    }
    if (!--b->refs) {
        lru_tail(c, b);
        c->ops.wake(c->ops.env);                          /* someone may wait for a free buffer */
    }
    c->ops.unlock(c->ops.env);
}

void bc_dirty(struct bcache *c, struct bbuf *b) {
    c->ops.lock(c->ops.env);
    b->flags |= BB_DIRTY;
    b->mark = 0;                                          /* changed: what was checked no longer holds */
    c->ops.unlock(c->ops.env);
}

void bc_pin(struct bcache *c, struct bbuf *b) {
    c->ops.lock(c->ops.env);
    b->pins++;
    c->ops.unlock(c->ops.env);
}

void bc_unpin(struct bcache *c, struct bbuf *b) {
    c->ops.lock(c->ops.env);
    int ok = b->pins != 0;
    if (ok) b->pins--;
    c->ops.unlock(c->ops.env);
    if (!ok) bug(c, "bc_unpin of a buffer not pinned");
}

/* Under the lock, b dirty and not in I/O: write it. DIRTY is cleared
 * before the write, so a change made while it is written marks it dirty
 * again. Returns with the lock held. */
static int write_one(struct bcache *c, struct bbuf *b) {
    b->flags = (b->flags & ~(uint32_t)BB_DIRTY) | BB_IO;
    c->ops.unlock(c->ops.env);
    int r = c->ops.write(c->ops.dev, b->blk, b->data);
    c->ops.lock(c->ops.env);
    b->flags &= ~(uint32_t)BB_IO;
    if (r) b->flags |= BB_DIRTY;
    else c->writes++;
    c->ops.wake(c->ops.env);
    return r;
}

static int do_flush(struct bcache *c) {
    int r = c->ops.flush(c->ops.dev);
    c->ops.lock(c->ops.env);
    if (!r) c->flushes++;
    c->ops.unlock(c->ops.env);
    return r;
}

int bc_write_list(struct bcache *c, struct bbuf *const *list, int n, int flush) {
    c->ops.lock(c->ops.env);
    for (int i = 0; i < n; i++) {
        struct bbuf *b = list[i];
        while (b->flags & BB_IO) wait_locked(c);
        if (!(b->flags & BB_DIRTY)) continue;
        int r = write_one(c, b);
        if (r) {
            c->ops.unlock(c->ops.env);
            return r;
        }
    }
    c->ops.unlock(c->ops.env);
    return flush ? do_flush(c) : 0;
}

int bc_sync(struct bcache *c) {
    int first = 0;
    c->ops.lock(c->ops.env);
    for (uint32_t i = 0; i < c->nbuf; i++) {
        struct bbuf *b = &c->bufs[i];
        if (b->flags & BB_IO) {                           /* someone else is writing or reading it */
            wait_locked(c);
            i--;
            continue;
        }
        if (!(b->flags & BB_DIRTY) || b->pins || b->refs) continue;   /* a holder may be changing it */
        int r = write_one(c, b);
        if (r && !first) first = r;
    }
    c->ops.unlock(c->ops.env);
    int r = do_flush(c);
    return first ? first : r;
}

uint32_t bc_dirty_count(struct bcache *c) {
    uint32_t n = 0;
    c->ops.lock(c->ops.env);
    for (uint32_t i = 0; i < c->nbuf; i++) n += (c->bufs[i].flags & BB_DIRTY) != 0;
    c->ops.unlock(c->ops.env);
    return n;
}
