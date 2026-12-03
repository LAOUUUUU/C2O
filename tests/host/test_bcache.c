/* Host tests for the buffer cache (kernel/blk/bcache.c, disk lane D3),
 * over the crash disk: hits and misses, no read for a block about to be
 * overwritten, least-recently-used reuse, a dirty victim written before
 * its buffer is reused, pinned blocks never reaching the disk early,
 * write lists in order with one flush, errors, a full cache, and 100,000
 * random operations on an 8-buffer cache against a model, with crashes
 * checked at random points. Single-threaded: the lock and the sleeping
 * are no-ops here (the boot tests run it on 4 CPUs). Our own code. */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include "bcache.h"
#include "c2o_abi.h"
#include "check.h"
#include "crashdisk.h"
#include <signal.h>
#include <stdio.h>

#define BS 512
static struct crashdisk disk;
static int fail_read_blk = -1, fail_write_blk = -1, reads, writes, flushes;

static int d_read(void *dev, uint64_t blk, void *buf) {
    (void)dev;
    reads++;
    return (int64_t)blk == fail_read_blk ? C2O_EIO : cd_read(&disk, blk, buf) ? C2O_EINVAL : 0;
}
static int d_write(void *dev, uint64_t blk, const void *buf) {
    (void)dev;
    writes++;
    return (int64_t)blk == fail_write_blk ? C2O_EIO : cd_write(&disk, blk, buf) ? C2O_EINVAL : 0;
}
static int d_flush(void *dev) {
    (void)dev;
    flushes++;
    cd_flush(&disk);
    return 0;
}
static int locked;
static void e_lock(void *e) { (void)e; CHECK(!locked); locked = 1; }
static void e_unlock(void *e) { (void)e; CHECK(locked); locked = 0; }
static uint32_t e_seq(void *e) { (void)e; return 0; }
static void e_wait(void *e, uint32_t s) { (void)e; (void)s; CHECK(!"waited: nothing can wake a single thread"); }
static void e_wake(void *e) { (void)e; }
static int bugs;
static void e_bug(void *e, const char *what) { (void)e; (void)what; bugs++; }

static struct bc_ops OPS = { 0, d_read, d_write, d_flush, 0, e_lock, e_unlock, e_seq, e_wait, e_wake, e_bug };

static struct bcache cache;
static struct bbuf bufs[64];
static struct bbuf *hash[64];
static uint8_t data[64][BS];

static void setup(uint32_t nbuf, uint64_t nblocks) {
    if (disk.durable) cd_fini(&disk);
    struct cd_mem m = { malloc, free };
    CHECK(cd_init(&disk, BS, nblocks, m) == 0);
    memset(bufs, 0, sizeof bufs);
    memset(hash, 0, sizeof hash);
    for (uint32_t i = 0; i < nbuf; i++) bufs[i].data = data[i];
    CHECK(bc_init(&cache, OPS, BS, nbuf, bufs, hash, 64) == 0);
    reads = writes = flushes = 0;
    fail_read_blk = fail_write_blk = -1;
}

static struct bbuf *get(uint64_t blk, int fill) {
    struct bbuf *b = 0;
    CHECK(bc_get(&cache, blk, fill, &b) == 0 && b && b->blk == blk);
    return b;
}

static void set(struct bbuf *b, uint8_t v) {
    memset(b->data, v, BS);
    bc_dirty(&cache, b);
}

static uint8_t on_disk(uint64_t blk) {       /* what a crash now would leave there */
    uint8_t *img = malloc(disk.nblocks * BS);
    cd_crash_subset(&disk, img, 0);
    uint8_t v = img[blk * BS];
    free(img);
    return v;
}

static void test_basics(void) {
    setup(4, 64);
    uint8_t b0[BS];
    memset(b0, 0x11, BS);
    cd_write(&disk, 5, b0);
    struct bbuf *b = get(5, 1);
    CHECK(b->data[0] == 0x11 && reads == 1 && cache.misses == 1);
    bc_put(&cache, b);
    b = get(5, 1);
    CHECK(reads == 1 && cache.hits == 1);
    bc_put(&cache, b);
    b = get(9, 0);                                   /* no read: the caller fills it */
    CHECK(reads == 1);
    set(b, 0x22);
    bc_put(&cache, b);
    CHECK(bc_dirty_count(&cache) == 1 && writes == 0);
    CHECK(bc_sync(&cache) == 0 && writes == 1 && flushes == 1 && on_disk(9) == 0x22);
    /* The mark: kept while the bytes stay, zeroed when they change or are reloaded. */
    b = get(9, 1);
    b->mark = 7;
    bc_put(&cache, b);
    b = get(9, 1);
    CHECK(b->mark == 7);
    bc_dirty(&cache, b);
    CHECK(b->mark == 0);
    b->mark = 5;
    bc_put(&cache, b);
    CHECK(bc_sync(&cache) == 0 && writes == 2);
    for (int k = 20; k < 24; k++) {                  /* push 9 out; every buffer left with a mark */
        b = get((uint64_t)k, 1);
        b->mark = 3;
        bc_put(&cache, b);
    }
    b = get(9, 1);
    CHECK(b->mark == 0);
    bc_put(&cache, b);
    CHECK(bc_dirty_count(&cache) == 0);
    CHECK(bc_sync(&cache) == 0 && writes == 2);       /* nothing dirty: no more writes (a flush is fine) */
    CHECK(!locked);
}

static void test_lru(void) {
    setup(4, 64);
    for (int i = 0; i < 4; i++) bc_put(&cache, get((uint64_t)i, 1));
    bc_put(&cache, get(0, 1));                       /* 0 is now the most recent */
    bc_put(&cache, get(10, 1));                      /* evicts 1, the least recent */
    CHECK(cache.evictions == 1);
    int r0 = reads;
    bc_put(&cache, get(0, 1));
    CHECK(reads == r0);                              /* 0 still cached */
    bc_put(&cache, get(1, 1));
    CHECK(reads == r0 + 1);                          /* 1 was evicted */
    /* A held buffer is never evicted. */
    setup(2, 64);
    struct bbuf *h = get(1, 1);
    bc_put(&cache, get(2, 1));
    bc_put(&cache, get(3, 1));
    CHECK(h->blk == 1 && h->refs == 1);
    bc_put(&cache, h);
    /* All held: bc_get waits for a put (the thread test shows it); all
     * held and pinned: C2O_EAGAIN, since waiting can't help. */
    struct bbuf *x = get(4, 1), *y = get(5, 1), *z = 0;
    bc_pin(&cache, x);
    bc_pin(&cache, y);
    CHECK(bc_get(&cache, 6, 1, &z) == C2O_EAGAIN && !z);
    bc_unpin(&cache, x);
    bc_unpin(&cache, y);
    bc_put(&cache, x);
    bc_put(&cache, y);
}

static void test_dirty_eviction(void) {
    setup(2, 64);
    struct bbuf *b = get(7, 0);
    set(b, 0x77);
    bc_put(&cache, b);
    bc_put(&cache, get(8, 1));
    bc_put(&cache, get(9, 1));                       /* evicts 7: written first */
    CHECK(writes == 1 && cd_read(&disk, 7, data[63]) == 0 && data[63][0] == 0x77);
    CHECK(on_disk(7) == 0);                          /* written, not flushed: a crash could lose it */
    CHECK(bc_sync(&cache) == 0 && on_disk(7) == 0x77);
    /* A write error on eviction: the victim stays dirty and cached. */
    setup(1, 64);
    b = get(3, 0);
    set(b, 0x33);
    bc_put(&cache, b);
    fail_write_blk = 3;
    struct bbuf *o = 0;
    CHECK(bc_get(&cache, 4, 1, &o) == C2O_EIO && !o);
    CHECK(bc_dirty_count(&cache) == 1);
    fail_write_blk = -1;
    bc_put(&cache, get(4, 1));
    CHECK(on_disk(3) == 0 && cd_read(&disk, 3, data[63]) == 0 && data[63][0] == 0x33);
    /* A victim whose write fails: the next candidate is tried instead. */
    setup(2, 64);
    b = get(1, 0); set(b, 0x11); bc_put(&cache, b);
    b = get(2, 0); set(b, 0x12); bc_put(&cache, b);
    fail_write_blk = 1;
    b = get(3, 1);                                   /* 1 fails, 2 is written and reused */
    CHECK(b && bc_dirty_count(&cache) == 1);
    bc_put(&cache, b);
    fail_write_blk = -1;
}

static void test_misuse(void) {
    setup(2, 64);
    struct bbuf *b = get(1, 1);
    bc_put(&cache, b);
    bugs = 0;
    bc_put(&cache, b);                               /* a second put */
    CHECK(bugs == 1);
    bc_unpin(&cache, b);                             /* never pinned */
    CHECK(bugs == 2 && b->pins == 0);
    /* Sync leaves a held buffer alone: its holder may be half-way through. */
    b = get(5, 0);
    set(b, 0x55);
    CHECK(bc_sync(&cache) == 0 && on_disk(5) == 0 && bc_dirty_count(&cache) == 1);
    bc_put(&cache, b);
    CHECK(bc_sync(&cache) == 0 && on_disk(5) == 0x55);
}

static void test_pins(void) {
    setup(4, 64);
    struct bbuf *b = get(20, 0);
    set(b, 0x20);
    bc_pin(&cache, b);
    bc_put(&cache, b);
    CHECK(bc_sync(&cache) == 0 && on_disk(20) == 0 && writes == 0);   /* pinned: not yet */
    /* A pinned buffer isn't evicted either: fill the rest. */
    for (int i = 0; i < 6; i++) bc_put(&cache, get(30 + (uint64_t)i, 1));
    CHECK(writes == 0);
    struct bbuf *again = get(20, 1);
    CHECK(again == b && again->data[0] == 0x20);
    /* The journal writes it by name (pinned) when it chooses... */
    CHECK(bc_write_list(&cache, &again, 1, 1) == 0 && on_disk(20) == 0x20);
    set(again, 0x21);
    bc_unpin(&cache, again);
    bc_put(&cache, again);
    /* ...and once unpinned, sync takes it. */
    CHECK(bc_sync(&cache) == 0 && on_disk(20) == 0x21);
    /* All pinned: EAGAIN. */
    setup(2, 64);
    struct bbuf *p = get(1, 0), *q = get(2, 0), *r = 0;
    set(p, 1); set(q, 2);
    bc_pin(&cache, p); bc_pin(&cache, q);
    bc_put(&cache, p); bc_put(&cache, q);
    CHECK(bc_get(&cache, 3, 1, &r) == C2O_EAGAIN);
}

static void test_write_list(void) {
    setup(8, 64);
    struct bbuf *l[3];
    for (int i = 0; i < 3; i++) {
        l[i] = get(40 + (uint64_t)i, 0);
        set(l[i], (uint8_t)(0x40 + i));
    }
    CHECK(bc_write_list(&cache, l, 3, 0) == 0 && writes == 3 && flushes == 0);
    /* In order: the crash disk's log holds 40, 41, 42. */
    CHECK(disk.nlog == 3 && disk.log[0].blk == 40 && disk.log[2].blk == 42);
    CHECK(bc_dirty_count(&cache) == 0 && on_disk(41) == 0);
    set(l[1], 0x51);
    CHECK(bc_write_list(&cache, &l[1], 1, 1) == 0 && flushes == 1 && on_disk(41) == 0x51 && on_disk(40) == 0x40);
    for (int i = 0; i < 3; i++) bc_put(&cache, l[i]);
    /* A write error stops the list there; the rest stay dirty. */
    for (int i = 0; i < 3; i++) set(l[i] = get(50 + (uint64_t)i, 0), 1);
    fail_write_blk = 51;
    CHECK(bc_write_list(&cache, l, 3, 1) == C2O_EIO && bc_dirty_count(&cache) == 2 && flushes == 1);
    fail_write_blk = -1;
    for (int i = 0; i < 3; i++) bc_put(&cache, l[i]);
    /* A read error: the get fails, nothing is cached, the next try reads again. */
    fail_read_blk = 60;
    struct bbuf *e = 0;
    int r0 = reads;
    CHECK(bc_get(&cache, 60, 1, &e) == C2O_EIO && !e);
    fail_read_blk = -1;
    bc_put(&cache, get(60, 1));
    CHECK(reads == r0 + 2);
}

/* Random operations on 8 buffers over 64 blocks against a model of what
 * every block holds now (mem) and what a crash must keep (synced). */
static void test_random(void) {
    setup(8, 64);
    uint8_t mem[64] = { 0 }, synced[64] = { 0 };
    /* Since the last sync, the values each block was given (any of them, or
     * the synced one, may be what a crash leaves). */
    static uint8_t since[64][256];
    static int nsince[64];
    memset(nsince, 0, sizeof nsince);
    uint64_t x = 11;
    uint8_t *img = malloc(64 * BS);
    struct bbuf *held[4] = { 0 };
    for (int i = 0; i < 100000; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint64_t blk = (x >> 8) % 64;
        int op = (int)(x % 100);
        if (op < 40) {                                /* read through the cache */
            struct bbuf *b;
            if (bc_get(&cache, blk, 1, &b) == 0) {
                CHECK(b->data[0] == mem[blk]);
                bc_put(&cache, b);
            }
        } else if (op < 75) {                         /* change a block */
            struct bbuf *b;
            if (bc_get(&cache, blk, (x >> 30) & 1, &b) == 0) {
                uint8_t v = (uint8_t)(x >> 40) | 1;
                set(b, v);
                mem[blk] = v;
                if (nsince[blk] < 256) since[blk][nsince[blk]++] = v;
                bc_put(&cache, b);
            }
        } else if (op < 85) {                         /* hold one for a while */
            int s = (int)((x >> 50) % 4);
            if (held[s]) bc_put(&cache, held[s]), held[s] = 0;
            else if (bc_get(&cache, blk, 1, &held[s]) != 0) held[s] = 0;
        } else if (op < 90) {
            CHECK(bc_sync(&cache) == 0);
            for (int k = 0; k < 64; k++) {
                int held_k = 0;
                for (int s = 0; s < 4; s++) held_k |= held[s] && held[s]->blk == (uint64_t)k;
                if (held_k) continue;                 /* sync left it: its holder may be changing it */
                synced[k] = mem[k];
                nsince[k] = 0;
            }
        } else {
            /* A crash now, writes landing in any order: every block is its
             * last synced value or one it was given since. */
            uint32_t n = cd_pending(&disk);
            uint8_t *fate = malloc(n + 1);
            uint32_t *order = malloc((n + 1) * sizeof *order);
            for (uint32_t k = 0; k < n; k++) {
                x ^= x << 13, x ^= x >> 7, x ^= x << 17;
                fate[k] = (uint8_t)(x & 1);
                order[k] = k;
            }
            for (uint32_t k = n; k > 1; k--) {
                x ^= x << 13, x ^= x >> 7, x ^= x << 17;
                uint32_t j = (uint32_t)(x % k), t = order[k - 1];
                order[k - 1] = order[j], order[j] = t;
            }
            cd_crash_ordered(&disk, img, fate, 0, order);
            for (int k = 0; k < 64; k++) {
                int ok = img[k * BS] == synced[k] || nsince[k] >= 256;
                for (int j = 0; j < nsince[k] && !ok; j++) ok = img[k * BS] == since[k][j];
                CHECK(ok);
            }
            free(fate);
            free(order);
        }
        CHECK(!locked);
    }
    for (int s = 0; s < 4; s++)
        if (held[s]) bc_put(&cache, held[s]);
    CHECK(bc_sync(&cache) == 0);
    cd_crash_subset(&disk, img, 0);
    for (int k = 0; k < 64; k++) CHECK(img[k * BS] == mem[k]);
    free(img);
}

/* ---- real threads: the waits and wakes ---- */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static uint32_t gen;
static void t_lock(void *e) { (void)e; pthread_mutex_lock(&mu); }
static void t_unlock(void *e) { (void)e; pthread_mutex_unlock(&mu); }
static uint32_t t_seq(void *e) { (void)e; return gen; }
static void t_wait(void *e, uint32_t s) {
    (void)e;
    pthread_mutex_lock(&mu);
    while (gen == s) pthread_cond_wait(&cv, &mu);
    pthread_mutex_unlock(&mu);
}
static void t_wake(void *e) { (void)e; gen++; pthread_cond_broadcast(&cv); }   /* called with mu held */
static pthread_mutex_t dmu = PTHREAD_MUTEX_INITIALIZER;   /* the model disk itself */
static int t_read(void *dev, uint64_t blk, void *buf) {
    (void)dev;
    usleep(20);                                       /* let others run into the buffer in I/O */
    pthread_mutex_lock(&dmu);
    int r = cd_read(&disk, blk, buf);
    pthread_mutex_unlock(&dmu);
    return r;
}
static int t_write(void *dev, uint64_t blk, const void *buf) {
    (void)dev;
    usleep(20);
    pthread_mutex_lock(&dmu);
    int r = cd_write(&disk, blk, buf);
    pthread_mutex_unlock(&dmu);
    return r;
}
static int t_flush(void *dev) {
    (void)dev;
    pthread_mutex_lock(&dmu);
    cd_flush(&disk);
    pthread_mutex_unlock(&dmu);
    return 0;
}

#define TT 8
#define TB 16
static pthread_rwlock_t blkmu[TB];                   /* readers share a block, writers have it alone (as a file system would) */
static uint32_t tlast[TB];
static volatile int tbad;

static void *tworker(void *arg) {
    uint64_t x = (uint64_t)(uintptr_t)arg * 2654435761u + 1;
    for (int i = 0; i < 4000 && !tbad; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint64_t k = (x >> 8) % TB;
        int op = (int)(x % 10);
        if (op < 5) {                                 /* read: the block is whole and not older than its writer left it */
            pthread_rwlock_rdlock(&blkmu[k]);
            struct bbuf *b;
            if (bc_get(&cache, k, 1, &b)) { tbad = 1; pthread_rwlock_unlock(&blkmu[k]); break; }
            uint32_t v = ((uint32_t *)b->data)[0];
            for (int w = 1; w < BS / 4; w++)
                if (((uint32_t *)b->data)[w] != v) tbad = 2;
            if (v != tlast[k]) tbad = 3;
            bc_put(&cache, b);
            pthread_rwlock_unlock(&blkmu[k]);
        } else if (op < 9) {                          /* write */
            pthread_rwlock_wrlock(&blkmu[k]);
            struct bbuf *b;
            if (bc_get(&cache, k, (x >> 30) & 1, &b)) { tbad = 4; pthread_rwlock_unlock(&blkmu[k]); break; }
            uint32_t v = ++tlast[k];
            for (int w = 0; w < BS / 4; w++) ((uint32_t *)b->data)[w] = v;
            bc_dirty(&cache, b);
            bc_put(&cache, b);
            pthread_rwlock_unlock(&blkmu[k]);
        } else if (bc_sync(&cache)) {
            tbad = 5;
        }
    }
    return 0;
}

static void watchdog(int sig) {
    (void)sig;
    static const char m[] = "test_bcache: threads hung (a lost wakeup?)\n";
    (void)!write(2, m, sizeof m - 1);
    _exit(1);
}

/* One thread holds every buffer; another's bc_get must wait for, and be
 * woken by, a put (nothing else happens meanwhile). */
static struct bbuf *pw_held[2];
static volatile int pw_got;
static void *pw_waiter(void *arg) {
    (void)arg;
    struct bbuf *b;
    if (bc_get(&cache, 9, 1, &b) == 0) {
        pw_got = 1;
        bc_put(&cache, b);
    }
    return 0;
}

static void test_put_wakes(void) {
    setup(2, 64);
    cache.ops.read = t_read, cache.ops.write = t_write, cache.ops.flush = t_flush;
    cache.ops.lock = t_lock, cache.ops.unlock = t_unlock, cache.ops.seq = t_seq, cache.ops.wait = t_wait, cache.ops.wake = t_wake;
    bc_get(&cache, 1, 1, &pw_held[0]);
    bc_get(&cache, 2, 1, &pw_held[1]);
    signal(SIGALRM, watchdog);
    alarm(30);
    pthread_t th;
    pthread_create(&th, 0, pw_waiter, 0);
    usleep(100000);
    CHECK(!pw_got);                                   /* waiting: every buffer is held */
    bc_put(&cache, pw_held[0]);                       /* only this can wake it */
    pthread_join(th, 0);
    alarm(0);
    CHECK(pw_got);
    bc_put(&cache, pw_held[1]);
}

static void test_threads(void) {
    setup(6, 64);                                     /* fewer buffers than blocks: evictions under contention */
    cache.ops.read = t_read, cache.ops.write = t_write, cache.ops.flush = t_flush;
    cache.ops.lock = t_lock, cache.ops.unlock = t_unlock, cache.ops.seq = t_seq, cache.ops.wait = t_wait, cache.ops.wake = t_wake;
    for (int k = 0; k < TB; k++) pthread_rwlock_init(&blkmu[k], 0);
    signal(SIGALRM, watchdog);
    alarm(120);
    pthread_t th[TT];
    for (int i = 0; i < TT; i++) pthread_create(&th[i], 0, tworker, (void *)(uintptr_t)i);
    for (int i = 0; i < TT; i++) pthread_join(th[i], 0);
    alarm(0);
    if (tbad) printf("  threads: failure %d\n", tbad);
    CHECK(tbad == 0);
    CHECK(bc_sync(&cache) == 0);
    uint8_t *img = malloc(64 * BS);
    cd_crash_subset(&disk, img, 0);                   /* after the last sync nothing is pending */
    for (int k = 0; k < TB; k++) CHECK(((uint32_t *)(img + k * BS))[0] == tlast[k]);
    free(img);
    printf("  threads: %d x 4000 operations on %d shared blocks through 6 buffers (%llu evictions)\n", TT, TB,
           (unsigned long long)cache.evictions);
}

int main(void) {
    test_basics();
    test_lru();
    test_dirty_eviction();
    test_misuse();
    test_pins();
    test_write_list();
    test_random();
    test_put_wakes();
    test_threads();
    cd_fini(&disk);
    CHECK_DONE("test_bcache");
}
