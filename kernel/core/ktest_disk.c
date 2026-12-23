/* Boot-time tests for the disk lane's D1 (decision 027): c2o.test=
 *   disk-write   a pattern over the first MiB and the last 64 KiB, flushed
 *   disk-read    that pattern, written by the previous boot, is intact
 *   disk-rw      round trips of many sizes and alignments, the bounds,
 *                8 threads at once, then user/disktest on /dev/vd0
 *   disk-ro      a read-only disk: EROFS, reads work, disktest ro
 *   disk-pressure 40 threads on a disk with an 8-entry queue: every slot
 *                and the queue full, nothing lost
 *   disk-dead    the device killed while 8 threads use it: every caller
 *                gets C2O_EIO, nobody hangs, the queue memory comes back
 *   disk-ioerr   QEMU fails one sector's reads and another's writes
 *                (blkdebug): those requests get C2O_EIO, the rest work
 *   disk-9p-rw   the host's folder: user/hosttest, then 4 threads
 *                reading 1 MiB and 2 writing 256 KiB at once
 *   disk-9p-ro   a read-only share: hosttest ro
 *   disk-9p-none no share: no /host
 *   disk-gpt-ok  tools/mkdisk.py --layout test: five partitions as
 *                /dev/vd0p1-p5 with the right sizes, types and starts;
 *                a partition's blocks are its disk's, shifted; nothing
 *                past its end
 *   disk-gpt-backup  the same with the primary table wiped: the backup
 *   disk-gpt-bad both copies damaged: the whole disk only
 *   disk-cache   D3: 8 threads through a 32-buffer cache over vd0
 *                (evictions of dirty blocks, waits on blocks in I/O,
 *                syncs from every thread); then every block on the disk
 *                is the last one written
 *   disk-crash   D3: the cache over the crash disk: a pinned block never
 *                reaches it early; 4 threads write and sync, power cuts
 *                (lost, kept and torn writes) leave every sector at least
 *                as new as its writer's last sync
 *   disk-timeout D3: a request the device never sees times out: EIO, the
 *                disk given up
 *   disk-c2fs-ro D4: the c2o-data partition's c2fs volume (tools/c2fs.py)
 *                mounted read-only at /data; user/c2fstest reads it all
 *   disk-c2fs-fold the same made with --fold: other spellings
 *   disk-c2fs-badino the same with one file's inode damaged: it is listed
 *                with size 0 and the listing goes on
 *   disk-c2fs-rw D5: the volume mounted read-write; user/c2fsrw changes
 *                it every way, then it checks clean (c2fs_fsck)
 *   disk-c2fs-again the next boot on that disk: c2fsrw again finds it all
 *   disk-c2fs-dirty c2fsrw dirty syncs one file, then the power goes off
 *                without the volume being closed
 *   disk-c2fs-replayed the boot after that: the journal replayed, the
 *                synced file whole
 *   disk-c2fs-stress 8 threads changing and checking files through the VFS
 *   disk-c2fs-full fill the volume: ENOSPC, the space back after
 *   disk-c2fs-crash 20 power cuts on a copy of vd0 (a 2 MiB volume) on
 *                the crash disk: replay, whole files, orphans finished
 *   disk-two     two disks: each keeps its own data
 *   disk-none    no disk: no /dev/vd0
 * Each prints "c2o: test: ..." lines for tests/boot/cases.d/disk.sh (or
 * panics) and checks that every page comes back. Our own code. */
#include "bcache.h"
#include "c2fs.h"
#include "c2fs_rw.h"
#include "clock.h"
#include "kmalloc.h"
#include "psci.h"
#include "blk.h"
#include "timer.h"
#include "gpt.h"
#include "c2o_abi.h"
#include "disk_boot.h"
#include "kernel.h"
#include "ktest.h"
#include "pack.h"
#include "pmm.h"
#include "process.h"
#include "thread.h"
#include "vfs.h"
#include "vm.h"

#define FAIL(...) panic("disk test: " __VA_ARGS__)

static uint64_t word(uint64_t seed, uint64_t sector, uint64_t i) {
    uint64_t x = seed * 0x9e3779b97f4a7c15ull ^ sector * 0xbf58476d1ce4e5b9ull ^ i * 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x * 0x2545f4914f6cdd1dull;
}

static void fill(void *buf, uint64_t seed, uint64_t sector, uint64_t nsect) {
    uint64_t *w = buf;
    for (uint64_t s = 0; s < nsect; s++)
        for (uint64_t i = 0; i < 64; i++) w[s * 64 + i] = word(seed, sector + s, i);
}

/* The first sector that differs, or -1. */
static long differs(const void *buf, uint64_t seed, uint64_t sector, uint64_t nsect) {
    const uint64_t *w = buf;
    for (uint64_t s = 0; s < nsect; s++)
        for (uint64_t i = 0; i < 64; i++)
            if (w[s * 64 + i] != word(seed, sector + s, i)) return (long)s;
    return -1;
}

/* order-n pages in the linear map, released by put(). */
static void *get(unsigned order) {
    uint64_t pa = pmm_alloc(order);
    if (!pa) FAIL("no pages");
    return (void *)(uintptr_t)phys_to_virt(pa);
}
static void put(void *p, unsigned order) { pmm_free(virt_to_phys((uint64_t)(uintptr_t)p), order); }

static struct blkdev *disk(int i) {
    struct blkdev *d = blk_get(i);
    if (!d) FAIL("no disk %d (%d found)", i, blk_count());
    return d;
}

#define MIB_SECT 2048ull
#define TAIL_SECT 128ull
#define SEED 0xc2d15c

static void write_pattern(struct blkdev *d, uint64_t seed) {
    void *b = get(8);                         /* 1 MiB */
    fill(b, seed, 0, MIB_SECT);
    int r = blk_write(d, 0, b, MIB_SECT);
    if (r) FAIL("write the first MiB: %d", r);
    fill(b, seed, d->sectors - TAIL_SECT, TAIL_SECT);
    if ((r = blk_write(d, d->sectors - TAIL_SECT, b, TAIL_SECT))) FAIL("write the tail: %d", r);
    if ((r = blk_flush(d))) FAIL("flush: %d", r);
    put(b, 8);
}

static void check_pattern(struct blkdev *d, uint64_t seed, const char *what) {
    void *b = get(8);
    memset(b, 0, MIB_SECT * 512);
    int r = blk_read(d, 0, b, MIB_SECT);
    long at;
    if (r) FAIL("read the first MiB: %d", r);
    if ((at = differs(b, seed, 0, MIB_SECT)) >= 0) FAIL("%s: sector %ld differs", what, at);
    if ((r = blk_read(d, d->sectors - TAIL_SECT, b, TAIL_SECT))) FAIL("read the tail: %d", r);
    if ((at = differs(b, seed, d->sectors - TAIL_SECT, TAIL_SECT)) >= 0) FAIL("%s: tail sector %ld differs", what, at);
    put(b, 8);
}

/* Round trips: sizes around the request limit, buffers starting inside
 * a page (segments split at page ends). */
static void round_trips(struct blkdev *d) {
    static const uint64_t n[] = { 1, 7, 8, 9, 127, 128, 129, 255, 256, 257, 1000 };
    static const uint64_t skew[] = { 0, 512, 3584 };
    void *b = get(10);                        /* 4 MiB */
    uint64_t sector = 4096;                   /* 2 MiB in: clear of the pattern */
    int count = 0;
    for (unsigned i = 0; i < sizeof n / sizeof n[0]; i++)
        for (unsigned k = 0; k < sizeof skew / sizeof skew[0]; k++) {
            uint8_t *p = (uint8_t *)b + skew[k];
            uint64_t seed = 100 + i * 7 + k;
            fill(p, seed, sector, n[i]);
            int r = blk_write(d, sector, p, n[i]);
            if (r) FAIL("round trip write %lu at +%lu: %d", (unsigned long)n[i], (unsigned long)skew[k], r);
            memset(p, 0xa5, n[i] * 512);
            if ((r = blk_read(d, sector, p, n[i]))) FAIL("round trip read: %d", r);
            if (differs(p, seed, sector, n[i]) >= 0) FAIL("round trip %lu at +%lu differs", (unsigned long)n[i], (unsigned long)skew[k]);
            sector += n[i];
            count++;
        }
    /* Bounds. */
    if (blk_read(d, d->sectors - 1, b, 1)) FAIL("the last sector");
    if (blk_read(d, d->sectors, b, 1) != C2O_EINVAL) FAIL("a read at the end");
    if (blk_read(d, d->sectors - 1, b, 2) != C2O_EINVAL) FAIL("a read across the end");
    if (blk_read(d, UINT64_MAX, b, 1) != C2O_EINVAL) FAIL("a huge sector");
    if (blk_read(d, 0, b, 0)) FAIL("an empty read");
    put(b, 10);
    kprintf("c2o: test: disk-rw: %d round trips (1-1000 sectors, 3 alignments), bounds ok\n", count);
}

/* Threads, each on its own 512 KiB, writing and reading back at once. */
#define WORKERS 8
#define WORKERS_MAX 40
#define ROUNDS 40
static volatile int worker_bad;
static int worker(void *arg) {
    struct blkdev *d = blk_get(0);
    uint64_t id = (uint64_t)(uintptr_t)arg, base = 16384 + id * 1024;
    void *b = get(4);                         /* 64 KiB */
    uint64_t x = id + 1;
    for (int i = 0; i < ROUNDS; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint64_t n = 1 + x % 128, s = base + (x >> 8) % (1024 - n);
        fill(b, x, s, n);
        if (blk_write(d, s, b, n) || (i % 8 == 0 && blk_flush(d))) { worker_bad = 1; break; }
        memset(b, 0, n * 512);
        if (blk_read(d, s, b, n) || differs(b, x, s, n) >= 0) { worker_bad = 1; break; }
    }
    put(b, 4);
    return 0;
}

static void stress(const char *name, int n) {
    struct thread *t[WORKERS_MAX];
    for (int i = 0; i < n; i++)
        if (!(t[i] = thread_create("disk", worker, (void *)(uintptr_t)i, THREAD_ANY_CPU))) FAIL("thread %d", i);
    for (int i = 0; i < n; i++) thread_join(t[i], 0);
    if (worker_bad) FAIL("a worker's data came back wrong");
    kprintf("c2o: test: %s: %d threads x %d rounds, every block back\n", name, n, ROUNDS);
}

/* Two threads writing through one open file of /dev/vd0: the offset is
 * shared, so every block lands somewhere of its own (none overwritten). */
#define SHARED_N 150
#define SHARED_AT (24ull << 20)
static struct file *shared_f;
static int shared_writer(void *arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    uint64_t *b = get(0);
    for (uint64_t i = 0; i < SHARED_N; i++) {
        memset(b, 0, 512);
        b[0] = 0x5aa5d15c00000000ull | id << 16 | i;
        struct iobuf io = IOBUF_KERNEL(b);
        if (vfs_write(shared_f, &io, 512) != 512) { worker_bad = 1; break; }
    }
    put(b, 0);
    return 0;
}

static void shared_offset(void) {
    if (vfs_open("/", "/dev/vd0", 8, C2O_O_READ | C2O_O_WRITE, &shared_f)) FAIL("open /dev/vd0");
    if (vfs_seek(shared_f, (int64_t)SHARED_AT, C2O_SEEK_SET) != (long)SHARED_AT) FAIL("seek");
    struct thread *t[2];
    for (int i = 0; i < 2; i++)
        if (!(t[i] = thread_create("shared", shared_writer, (void *)(uintptr_t)i, THREAD_ANY_CPU))) FAIL("thread");
    for (int i = 0; i < 2; i++) thread_join(t[i], 0);
    if (worker_bad) FAIL("a shared-offset write failed");
    if (vfs_seek(shared_f, 0, C2O_SEEK_CUR) != (long)(SHARED_AT + 2 * SHARED_N * 512)) FAIL("the shared offset");
    vfs_close(shared_f);
    uint64_t *b = get(8);
    if (blk_read(blk_get(0), SHARED_AT / 512, b, 2 * SHARED_N)) FAIL("read back");
    static uint8_t seen[2][SHARED_N];
    memset(seen, 0, sizeof seen);
    for (int k = 0; k < 2 * SHARED_N; k++) {
        uint64_t w = b[k * 64], id = (w >> 16) & 0xffff, i = w & 0xffff;
        if ((w >> 32) != 0x5aa5d15cull || id > 1 || i >= SHARED_N || seen[id][i]++) FAIL("block %d: %lx", k, (unsigned long)w);
    }
    put(b, 8);
    kprintf("c2o: test: disk-rw: two threads on one open file: %d blocks, each in a place of its own\n", 2 * SHARED_N);
}

/* devctl FLUSH on /dev/vd0 sends a FLUSH request. */
static void devctl_flush(void) {
    struct file *f;
    struct blkdev *d = blk_get(0);
    if (vfs_open("/", "/dev/vd0", 8, C2O_O_READ, &f)) FAIL("open /dev/vd0");
    uint64_t before = d->flushes;
    struct iobuf io = IOBUF_KERNEL(0);
    long r = vfs_devctl(f, C2O_DEVCTL_BLK_FLUSH, &io, 0);
    if (r || d->flushes != before + 1) FAIL("devctl FLUSH: %ld, %lu flushes", r, (unsigned long)(d->flushes - before));
    vfs_close(f);
    kprintf("c2o: test: disk-rw: devctl FLUSH sent a flush\n");
}

/* QEMU's blkdebug fails reads of sector 4096 and writes of sector 8192
 * (tests/boot/cases.d/disk.sh): the device answers IOERR, the driver
 * gives C2O_EIO, and the disk keeps working. */
static void ioerr(void) {
    struct blkdev *d = disk(0);
    void *b = get(0);
    memset(b, 0x3c, 4096);
    if (blk_read(d, 4096, b, 1) != C2O_EIO) FAIL("a failing read wasn't EIO");
    if (blk_write(d, 8192, b, 1) != C2O_EIO) FAIL("a failing write wasn't EIO");
    if (blk_read(d, 4095, b, 1) || blk_write(d, 8191, b, 1) || blk_write(d, 4096, b, 1) || blk_read(d, 8192, b, 1))
        FAIL("a neighbour of a failing sector failed");
    if (blk_flush(d)) FAIL("flush after errors");
    struct file *f;
    if (vfs_open("/", "/dev/vd0", 8, C2O_O_READ, &f)) FAIL("open /dev/vd0");
    if (vfs_seek(f, 4096 * 512, C2O_SEEK_SET) != 4096 * 512) FAIL("seek");
    struct iobuf io = IOBUF_KERNEL(b);
    if (vfs_read(f, &io, 512) != C2O_EIO) FAIL("/dev/vd0 read of the failing sector");
    if (vfs_seek(f, 0, C2O_SEEK_CUR) != 4096 * 512) FAIL("the offset moved over a failed read");
    vfs_close(f);
    put(b, 0);
    kprintf("c2o: test: disk-ioerr: failed sectors give EIO, their neighbours and the disk still work\n");
}

/* Workers that run until the device dies under them. */
static volatile int dead_eio, dead_other;
static int doomed(void *arg) {
    struct blkdev *d = blk_get(0);
    uint64_t id = (uint64_t)(uintptr_t)arg;
    void *b = get(4);
    for (int i = 0; i < 100000; i++) {
        int r = (i & 1) ? blk_read(d, 16384 + id * 128, b, 128) : blk_write(d, 16384 + id * 128, b, 128);
        if (r == C2O_EIO) { __atomic_add_fetch(&dead_eio, 1, __ATOMIC_RELAXED); break; }
        if (r) { dead_other = r; break; }
    }
    put(b, 4);
    return 0;
}

static void dead(void) {
    struct thread *t[WORKERS];
    for (int i = 0; i < WORKERS; i++)
        if (!(t[i] = thread_create("doomed", doomed, (void *)(uintptr_t)i, THREAD_ANY_CPU))) FAIL("thread %d", i);
    thread_sleep_ms(50);
    if (virtio_blk_test_kill(0)) FAIL("kill");
    for (int i = 0; i < WORKERS; i++) thread_join(t[i], 0);
    if (dead_other || dead_eio != WORKERS) FAIL("after the kill: %d EIO, other error %d", dead_eio, dead_other);
    void *b = get(0);
    if (blk_read(blk_get(0), 0, b, 1) != C2O_EIO || blk_flush(blk_get(0)) != C2O_EIO) FAIL("a dead disk answered");
    put(b, 0);
    struct file *f;
    if (vfs_open("/", "/dev/vd0", 8, C2O_O_READ, &f)) FAIL("open the dead disk");
    uint64_t *k = get(0);
    struct iobuf io = IOBUF_KERNEL(k);
    if (vfs_read(f, &io, 512) != C2O_EIO) FAIL("a read of the dead /dev/vd0");
    put(k, 0);
    vfs_close(f);
    kprintf("c2o: test: disk-dead: %d threads each got EIO, nobody hung, later requests fail\n", WORKERS);
}

static void run_user(const char *mode) {
    char args[32] = "disktest";
    size_t ml = mode ? strlen(mode) : 0;
    if (mode) memcpy(args + 9, mode, ml + 1);
    int pid = process_spawn("/bin/disktest", args, 9 + (mode ? ml + 1 : 0), 0);
    if (pid <= 0) FAIL("can't start disktest (%d)", pid);
    int st = 999;
    if (process_wait(pid, &st, 0) != pid || st) FAIL("disktest %s ended with %d", mode ? mode : "", st);
}

/* ---- D7: the host's folder ---- */
static void run_hosttest(const char *mode) {
    char args[32] = "hosttest";
    size_t ml = mode ? strlen(mode) : 0;
    if (mode) memcpy(args + 9, mode, ml + 1);
    int pid = process_spawn("/bin/hosttest", args, 9 + (mode ? ml + 1 : 0), 0);
    if (pid <= 0) FAIL("can't start hosttest (%d)", pid);
    int st = 999;
    if (process_wait(pid, &st, 0) != pid || st) FAIL("hosttest %s ended with %d", mode ? mode : "", st);
}

static uint8_t big_byte(uint64_t i) { return (uint8_t)((i * 7 + (i >> 11)) & 0xff); }

static int host_reader(void *arg) {
    (void)arg;
    struct file *f;
    if (vfs_open("/", "/host/big.bin", 13, C2O_O_READ, &f)) { worker_bad = 1; return 0; }
    uint8_t *b = get(4);
    uint64_t at = 0;
    for (;;) {
        struct iobuf io = IOBUF_KERNEL(b);
        long r = vfs_read(f, &io, 65536);
        if (r <= 0) { if (r < 0) worker_bad = 1; break; }
        for (long i = 0; i < r; i++)
            if (b[i] != big_byte(at + (uint64_t)i)) { worker_bad = 1; break; }
        at += (uint64_t)r;
    }
    if (at != 1 << 20) worker_bad = 1;
    put(b, 4);
    vfs_close(f);
    return 0;
}

static int host_writer(void *arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    char path[24] = "/host/out/t0";
    path[11] = (char)('0' + id);
    struct file *f;
    if (vfs_open_mode("/", path, 12, C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, 0644, &f)) {
        worker_bad = 1;
        return 0;
    }
    uint8_t *b = get(6);                       /* 256 KiB */
    for (uint64_t i = 0; i < 256 * 1024; i++) b[i] = (uint8_t)(i * 3 + id);
    struct iobuf io = IOBUF_KERNEL(b);
    long r = vfs_write(f, &io, 256 * 1024);   /* the VFS moves at most C2O_IO_MAX per call */
    uint64_t done = r > 0 ? (uint64_t)r : 0;
    while (r > 0 && done < 256 * 1024) {
        io = IOBUF_KERNEL(b + done);
        r = vfs_write(f, &io, 256 * 1024 - done);
        if (r > 0) done += (uint64_t)r;
    }
    if (done != 256 * 1024 || vfs_seek(f, 0, C2O_SEEK_SET) != 0) worker_bad = 1;
    memset(b, 0, 256 * 1024);
    done = 0;
    while (done < 256 * 1024) {
        io = IOBUF_KERNEL(b + done);
        r = vfs_read(f, &io, 256 * 1024 - done);
        if (r <= 0) break;
        done += (uint64_t)r;
    }
    for (uint64_t i = 0; i < 256 * 1024 && !worker_bad; i++)
        if (b[i] != (uint8_t)(i * 3 + id)) worker_bad = 1;
    put(b, 6);
    vfs_close(f);
    return 0;
}

/* Two threads appending fixed 64-byte records through their own opens:
 * every record lands whole, none lost (appends are atomic). */
#define APP_N 200
static int host_appender(void *arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    struct file *f;
    if (vfs_open_mode("/", "/host/out/appends", 17, C2O_O_WRITE | C2O_O_CREATE | C2O_O_APPEND, 0644, &f)) {
        worker_bad = 1;
        return 0;
    }
    uint64_t rec[8];
    for (uint64_t i = 0; i < APP_N; i++) {
        for (int k = 0; k < 8; k++) rec[k] = 0xa99e9d00000000ull | id << 16 | i;
        struct iobuf io = IOBUF_KERNEL(rec);
        if (vfs_write(f, &io, sizeof rec) != sizeof rec) { worker_bad = 1; break; }
    }
    vfs_close(f);
    return 0;
}

static void host_appends(void) {
    struct thread *t[2];
    for (int i = 0; i < 2; i++)
        if (!(t[i] = thread_create("append", host_appender, (void *)(uintptr_t)i, THREAD_ANY_CPU))) FAIL("thread");
    for (int i = 0; i < 2; i++) thread_join(t[i], 0);
    struct file *f;
    uint64_t *b = get(5);
    if (worker_bad || vfs_open("/", "/host/out/appends", 17, C2O_O_READ, &f)) FAIL("appends");
    struct iobuf io = IOBUF_KERNEL(b);
    long r = vfs_read(f, &io, 2 * APP_N * 64);
    vfs_close(f);
    if (r != 2 * APP_N * 64) FAIL("appends: %ld bytes", r);
    static uint8_t seen[2][APP_N];
    memset(seen, 0, sizeof seen);
    for (int k = 0; k < 2 * APP_N; k++) {
        uint64_t w = b[k * 8], id = (w >> 16) & 0xffff, i = w & 0xffff;
        for (int j = 1; j < 8; j++)
            if (b[k * 8 + j] != w) FAIL("record %d torn", k);
        if ((w >> 32) != 0xa99e9dull || id > 1 || i >= APP_N || seen[id][i]++) FAIL("record %d: %lx", k, (unsigned long)w);
    }
    put(b, 5);
    kprintf("c2o: test: disk-9p-rw: 2 threads appending %d records each, every record whole and once\n", APP_N);
}

static void host_threads(void) {
    struct thread *t[6];
    for (int i = 0; i < 6; i++)
        if (!(t[i] = thread_create("host", i < 4 ? host_reader : host_writer, (void *)(uintptr_t)(i - 4), THREAD_ANY_CPU)))
            FAIL("thread %d", i);
    for (int i = 0; i < 6; i++) thread_join(t[i], 0);
    if (worker_bad) FAIL("a /host thread saw wrong data");
    kprintf("c2o: test: disk-9p-rw: 4 threads reading 1 MiB and 2 writing 256 KiB at once, all data right\n");
}

/* ---- D2: GPT partitions ---- */
static struct blkdev *by_name(const char *n) {
    for (int i = 0; i < blk_count(); i++)
        if (!strcmp(blk_get(i)->name, n)) return blk_get(i);
    FAIL("no %s", n);
}

static void gpt_parts(void) {
    if (blk_count() != 6) FAIL("%d block devices, want vd0 and 5 partitions", blk_count());
    struct blkdev *d = by_name("vd0");
    static const struct { const char *name, *type; uint64_t start, sectors; } want[5] = {
        { "vd0p1", "c2o-bootctl", 2048, 128 },     { "vd0p2", "c2o-sys", 4096, 16384 },
        { "vd0p3", "c2o-sys", 20480, 16384 },      { "vd0p4", "c2o-data", 36864, 32768 },
        { "vd0p5", "basic-data", 69632, 0 },     /* the rest: depends on the block size */
    };
    uint64_t per = d->block_size / 512;
    for (int i = 0; i < 5; i++) {
        struct blkdev *p = by_name(want[i].name);
        uint64_t sectors = want[i].sectors;
        if (!sectors) {
            /* Up to the last usable block: before the backup's array and header. */
            uint64_t array_blocks = 128 * 128 / d->block_size;
            sectors = d->sectors - (array_blocks + 1) * per - p->start;
        }
        if (p->parent != d || p->part != (uint32_t)i + 1 || p->start != want[i].start || p->sectors != sectors ||
            p->index != d->index || p->block_size != d->block_size || strcmp(gpt_type_name(p->type), want[i].type))
            FAIL("%s: part %u start %lu sectors %lu type %s", want[i].name, p->part, (unsigned long)p->start,
                 (unsigned long)p->sectors, gpt_type_name(p->type));
    }
    /* A partition's last blocks are its disk's, shifted by its start. */
    struct blkdev *p4 = by_name("vd0p4");
    uint8_t *b = get(1), *c = get(1);
    fill(b, 77, p4->sectors - 8, 8);
    if (blk_write(p4, p4->sectors - 8, b, 8) || blk_flush(p4)) FAIL("write the end of vd0p4");
    if (blk_read(d, p4->start + p4->sectors - 8, c, 8) || memcmp(b, c, 4096)) FAIL("vd0p4's end isn't the disk's");
    if (blk_write(p4, p4->sectors - per, b, 2 * per) != C2O_EINVAL || blk_read(p4, p4->sectors, c, per) != C2O_EINVAL)
        FAIL("vd0p4 let a request past its end");
    /* Its neighbour is untouched: write vd0p5's first block, read vd0p4's last. */
    fill(c, 78, 0, per);
    if (blk_write(by_name("vd0p5"), 0, c, per) || blk_read(p4, p4->sectors - per, c, per) ||
        memcmp(b + (8 - per) * 512, c, per * 512))
        FAIL("vd0p5's first block landed in vd0p4");
    put(b, 1);
    put(c, 1);
    /* The device file says what it is. */
    struct file *f;
    if (vfs_open("/", "/dev/vd0p4", 10, C2O_O_READ, &f)) FAIL("open /dev/vd0p4");
    struct c2o_blk_info info;
    struct iobuf io = IOBUF_KERNEL(&info);
    long r = vfs_devctl(f, C2O_DEVCTL_BLK_INFO, &io, sizeof info);
    vfs_close(f);
    uint8_t data[16];
    gpt_guid_parse(GPT_TYPE_C2O_DATA, data);
    if (r || info.part != 4 || info.start != 36864 || info.bytes != 32768ull * 512 || memcmp(info.type, data, 16))
        FAIL("vd0p4's info: %ld", r);
    kprintf("c2o: test: disk-gpt: 5 partitions with the right places, sizes and types; each keeps to its own blocks\n");
}

/* ---- D3: the buffer cache ---- */
/* A block's stamp: every 64-bit word says who wrote it, which block, which
 * generation (so a torn or misplaced block shows). */
static uint64_t stamp(uint64_t who, uint64_t blk, uint64_t gen) { return 0xcc00000000000000ull | who << 48 | blk << 24 | gen; }
static void stamp_fill(uint8_t *p, uint64_t w) {
    for (int i = 0; i < 512; i++) ((uint64_t *)p)[i] = w;
}

#define CT 8                       /* cache threads */
#define CBLK 64                    /* blocks per thread */
#define COPS 3000
static struct bcache *tcache;
static volatile int cache_bad;
static uint32_t cgen[CT][CBLK];

static int cache_worker(void *arg) {
    uint64_t t = (uint64_t)(uintptr_t)arg, base = 1024 + t * CBLK, x = t * 7919 + 1;
    for (int i = 0; i < COPS && !cache_bad; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint64_t k = (x >> 8) % CBLK, blk = base + k;
        struct bbuf *b;
        int fill = (x >> 20) % 4 != 0;
        if (bc_get(tcache, blk, fill, &b)) { cache_bad = 1; break; }
        if (fill && cgen[t][k] && ((uint64_t *)b->data)[0] != stamp(t, blk, cgen[t][k])) cache_bad = 2;
        if (!fill || (x >> 30) % 2) {
            cgen[t][k]++;
            stamp_fill(b->data, stamp(t, blk, cgen[t][k]));
            bc_dirty(tcache, b);
        }
        bc_put(tcache, b);
        if ((x >> 40) % 200 == 0 && bc_sync(tcache)) cache_bad = 3;
    }
    return 0;
}

static void cache_test(void) {
    struct blkdev *d = disk(0);
    if (!(tcache = bcache_open(d, 32))) FAIL("open a cache");
    struct bbuf *far;
    if (bc_get(tcache, d->sectors / 8, 1, &far) != C2O_EINVAL || bc_get(tcache, 1ull << 61, 1, &far) != C2O_EINVAL)
        FAIL("a block past the disk (or wrapping to sector 0) wasn't refused");
    struct thread *th[CT];
    for (int i = 0; i < CT; i++)
        if (!(th[i] = thread_create("cache", cache_worker, (void *)(uintptr_t)i, THREAD_ANY_CPU))) FAIL("thread");
    for (int i = 0; i < CT; i++) thread_join(th[i], 0);
    if (cache_bad) FAIL("a cache worker: %d", cache_bad);
    if (bc_sync(tcache)) FAIL("the last sync");
    uint64_t hits = tcache->hits, misses = tcache->misses, ev = tcache->evictions;
    bcache_close(tcache);
    /* Every block on the disk is the last one written (the cache is gone). */
    uint8_t *b = get(0);
    for (int t = 0; t < CT; t++)
        for (int k = 0; k < CBLK; k++) {
            uint64_t blk = 1024 + (uint64_t)t * CBLK + (uint64_t)k;
            if (!cgen[t][k]) continue;
            if (blk_read(d, blk * 8, b, 8)) FAIL("read back");
            for (int w = 0; w < 512; w++)
                if (((uint64_t *)b)[w] != stamp((uint64_t)t, blk, cgen[t][k])) FAIL("block %lu after sync", (unsigned long)blk);
        }
    put(b, 0);
    kprintf("c2o: test: disk-cache: %d threads x %d operations through 32 buffers (%lu hits, %lu misses, %lu evictions), every block on the disk is the last written\n",
            CT, COPS, (unsigned long)hits, (unsigned long)misses, (unsigned long)ev);
}

#define XT 4
#define XBLK 48
static struct blkdev *xdev;
static uint32_t xgen[XT][XBLK], xfloor[XT][XBLK];

static int crash_worker(void *arg) {
    uint64_t t = (uint64_t)(uintptr_t)arg & 0xff, round = (uint64_t)(uintptr_t)arg >> 8;
    uint64_t base = 64 + t * XBLK, x = t * 104729 + round * 7 + 3;
    for (int i = 0; i < 600 && !cache_bad; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint64_t k = (x >> 8) % XBLK, blk = base + k;
        struct bbuf *b;
        if (bc_get(tcache, blk, 0, &b)) { cache_bad = 1; break; }
        xgen[t][k]++;
        stamp_fill(b->data, stamp(t, blk, xgen[t][k]));
        bc_dirty(tcache, b);
        bc_put(tcache, b);
        if ((x >> 40) % 50 == 0) {
            uint32_t before[XBLK];
            memcpy(before, xgen[t], sizeof before);   /* everything this thread wrote so far */
            if (bc_sync(tcache)) { cache_bad = 3; break; }
            memcpy(xfloor[t], before, sizeof before);
        }
    }
    return 0;
}

/* After a power cut: every sector of every block is its writer's block,
 * from a generation at least the one its writer last synced. */
static void crash_check(void) {
    uint8_t *b = get(0);
    for (int t = 0; t < XT; t++)
        for (int k = 0; k < XBLK; k++) {
            uint64_t blk = 64 + (uint64_t)t * XBLK + (uint64_t)k;
            if (blk_read(xdev, blk * 8, b, 8)) FAIL("crash: read");
            for (int s = 0; s < 8; s++) {
                uint64_t w = ((uint64_t *)b)[s * 64];
                for (int j = 1; j < 64; j++)
                    if (((uint64_t *)b)[s * 64 + j] != w) FAIL("crash: a sector torn inside (block %lu)", (unsigned long)blk);
                uint64_t gen = w & 0xffffff;
                if (!xfloor[t][k] && !w) continue;          /* never synced, never landed */
                if ((w >> 56) != 0xcc || ((w >> 48) & 0xff) != (uint64_t)t || ((w >> 24) & 0xffffff) != blk ||
                    gen < xfloor[t][k] || gen > xgen[t][k])
                    FAIL("crash: block %lu sector %d: gen %lu, synced %u, last %u", (unsigned long)blk, s,
                         (unsigned long)gen, xfloor[t][k], xgen[t][k]);
            }
        }
    put(b, 0);
}

static void crash_test(void) {
    if (!(xdev = crashdev_new(2 << 20))) FAIL("crash disk");   /* two images in memory: kmalloc's largest block is under 4 MiB */
    /* A pinned block never reaches the disk before it is unpinned. */
    if (!(tcache = bcache_open(xdev, 16))) FAIL("open a cache");
    struct bbuf *b;
    if (bc_get(tcache, 5, 0, &b)) FAIL("get");
    stamp_fill(b->data, stamp(9, 5, 1));
    bc_dirty(tcache, b);
    bc_put(tcache, b);
    if (bc_sync(tcache) || bc_get(tcache, 5, 1, &b)) FAIL("sync");
    stamp_fill(b->data, stamp(9, 5, 2));
    bc_pin(tcache, b);
    bc_dirty(tcache, b);
    bc_put(tcache, b);
    if (bc_sync(tcache) || crashdev_pending(xdev)) FAIL("a pinned block was written");
    bcache_close(tcache);                                /* the pinned change dies with the cache */
    crashdev_crash(xdev, 77);
    uint8_t *p = get(0);
    if (blk_read(xdev, 5 * 8, p, 8) || ((uint64_t *)p)[0] != stamp(9, 5, 1)) FAIL("the synced block after a power cut");
    put(p, 0);
    /* Threads writing and syncing, then three power cuts. */
    for (int round = 0; round < 3; round++) {
        if (!(tcache = bcache_open(xdev, 16))) FAIL("open a cache");
        struct thread *th[XT];
        for (int i = 0; i < XT; i++)
            if (!(th[i] = thread_create("crash", crash_worker, (void *)(uintptr_t)(i | round << 8), THREAD_ANY_CPU))) FAIL("thread");
        for (int i = 0; i < XT; i++) thread_join(th[i], 0);
        if (cache_bad) FAIL("a crash worker: %d", cache_bad);
        uint32_t pending = crashdev_pending(xdev);
        bcache_close(tcache);                            /* dirty buffers die with the power */
        if (crashdev_crash(xdev, 1000 + (uint64_t)round)) FAIL("crash");
        crash_check();
        /* What survived is the disk now: a generation that landed is the floor. */
        uint8_t *q = get(0);
        for (int t = 0; t < XT; t++)
            for (int k = 0; k < XBLK; k++) {
                uint64_t blk = 64 + (uint64_t)t * XBLK + (uint64_t)k;
                blk_read(xdev, blk * 8, q, 8);
                uint32_t lo = 0xffffff;
                for (int s = 0; s < 8; s++) {
                    uint64_t w = ((uint64_t *)q)[s * 64];
                    uint32_t g = w ? (uint32_t)(w & 0xffffff) : 0;
                    if (g < lo) lo = g;
                }
                /* Torn blocks: rewrite whole at the newest gen so the next
                 * round starts from a block that is entirely one generation. */
                uint32_t hi = 0;
                for (int s = 0; s < 8; s++) {
                    uint64_t w = ((uint64_t *)q)[s * 64];
                    uint32_t g = w ? (uint32_t)(w & 0xffffff) : 0;
                    if (g > hi) hi = g;
                }
                if (hi != lo) {
                    stamp_fill(q, stamp((uint64_t)t, blk, hi));
                    blk_write(xdev, blk * 8, q, 8);
                }
                xgen[t][k] = xfloor[t][k] = hi;
            }
        blk_flush(xdev);
        put(q, 0);
        kprintf("c2o: test: disk-crash: power cut %d (%u writes pending): every sector at least as new as its last sync\n",
                round + 1, pending);
    }
    crashdev_free(xdev);
    kprintf("c2o: test: disk-crash: a pinned block never reached the disk before its unpin\n");
}

static void timeout_test(void) {
    struct blkdev *d = disk(0);
    uint8_t *b = get(0);
    if (blk_read(d, 0, b, 8)) FAIL("a read before");
    virtio_blk_test_hold(0, 1);
    uint64_t t0 = counter_now();
    int r = blk_read(d, 0, b, 8);
    uint64_t ms = (counter_now() - t0) * 1000 / counter_freq();
    if (r != C2O_EIO || ms < 900 || ms > 5000) FAIL("a request the device never saw: %d after %lu ms", r, (unsigned long)ms);
    if (blk_read(d, 0, b, 8) != C2O_EIO) FAIL("the disk answered after being given up");
    put(b, 0);
    kprintf("c2o: test: disk-timeout: a request the device never saw ended with EIO after %lu ms; the disk is given up\n",
            (unsigned long)ms);
}

/* ---- D4: c2fs, read-only ---- */
/* The first partition of type c2o-data, else the first whole disk. */
static struct blkdev *data_dev(void) {
    uint8_t want[16];
    gpt_guid_parse(GPT_TYPE_C2O_DATA, want);
    for (int i = 0; i < blk_count(); i++) {
        struct blkdev *b = blk_get(i);
        if (b->parent && !memcmp(b->type, want, 16)) return b;
    }
    return disk(0);
}

/* /bin/<prog> [mode]: prog is "c2fstest" (8 bytes) or "c2fsrw" (6). */
static void run_prog(const char *prog, const char *mode) {
    char args[48], bin[24] = "/bin/";
    size_t pl = strlen(prog), ml = mode ? strlen(mode) : 0;
    memcpy(args, prog, pl + 1);
    if (mode) memcpy(args + pl + 1, mode, ml + 1);
    memcpy(bin + 5, prog, pl + 1);
    int pid = process_spawn(bin, args, pl + 1 + (mode ? ml + 1 : 0), 0);
    if (pid <= 0) FAIL("can't start %s (%d)", prog, pid);
    int st = 999;
    if (process_wait(pid, &st, 0) != pid || st) FAIL("%s %s ended with %d", prog, mode ? mode : "", st);
}
static void run_c2fstest(const char *mode) { run_prog("c2fstest", mode); }

/* ---- D5: c2fs, read-write ---- */
static const char *const rw_names[] = { "disk-c2fs-rw", "disk-c2fs-again", "disk-c2fs-dirty",
                                        "disk-c2fs-replayed", "disk-c2fs-stress", "disk-c2fs-full" };
static int rw_name(const char *name) {
    for (unsigned i = 0; i < sizeof rw_names / sizeof rw_names[0]; i++)
        if (!strcmp(name, rw_names[i])) return 1;
    return 0;
}

static void c2fs_clean(const char *name) {
    static char msgs[512];
    int p = c2fs_check("/data", msgs, sizeof msgs);
    if (p) FAIL("%s: the volume has %d problem(s): %s", name, p, msgs);
    kprintf("c2o: test: %s: the volume checks clean\n", name);
}

static uint8_t spat(uint64_t t, uint64_t k, uint64_t gen, uint64_t i) {
    return (uint8_t)((i * 13 + (i >> 12) + gen * 7 + k * 3 + t * 101) & 0xff);
}

/* 8 threads through the VFS, each in its own directory, with a table of
 * what each of its files must hold. */
#define ST 8
#define SFILES 12
#define SOPS 160
static volatile int stress_bad;
static volatile uint64_t stress_ops;

static int stress_worker(void *arg) {
    uint64_t t = (uint64_t)(uintptr_t)arg, x = t * 2654435761u + 17;
    uint8_t *b = kmalloc(65536);
    struct { uint32_t gen, size; } tab[SFILES];
    memset(tab, 0, sizeof tab);
    char dir[16] = "/data/st0", path[24];
    dir[8] = (char)('0' + t);
    if (!b || vfs_mkdir("/", dir, 9)) { stress_bad = 1; kfree(b); return 0; }
    memcpy(path, dir, 9);
    path[9] = '/', path[10] = 'f';
    for (int i = 0; i < SOPS && !stress_bad; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        int k = (int)((x >> 8) % SFILES), op = (int)((x >> 20) % 10);
        path[11] = (char)('a' + k), path[12] = 0;
        struct file *f;
        int r = 0;
        if (op <= 3) {                                    /* write a new generation, read it back */
            uint32_t size = (uint32_t)((x >> 30) % 65536), gen = tab[k].gen + 1;
            if ((r = vfs_open_mode("/", path, 12, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, 0644, &f))) goto bad;
            for (uint32_t j = 0; j < size; j++) b[j] = spat(t, (uint64_t)k, gen, j);
            struct iobuf io = IOBUF_KERNEL(b);
            long w = vfs_write(f, &io, size);
            vfs_close(f);
            if (w != (long)size) { r = (int)w; goto bad; }
            tab[k].gen = gen, tab[k].size = size;
            op = 4;
        }
        if (op == 4 && tab[k].gen) {                      /* read back */
            if ((r = vfs_open("/", path, 12, C2O_O_READ, &f))) goto bad;
            memset(b, 0, 65536);
            struct iobuf io = IOBUF_KERNEL(b);
            long n = vfs_read(f, &io, 65536);
            vfs_close(f);
            if (n != (long)tab[k].size) { r = (int)n; goto bad; }
            for (uint32_t j = 0; j < tab[k].size; j++)
                if (b[j] != spat(t, (uint64_t)k, tab[k].gen, j)) { r = -1000 - (int)j; goto bad; }
        } else if (op == 5 && tab[k].gen) {               /* rename over another */
            int k2 = (k + 1 + (int)((x >> 40) % (SFILES - 1))) % SFILES;
            char p2[24];
            memcpy(p2, path, 13);
            p2[11] = (char)('a' + k2);
            if ((r = vfs_rename("/", path, 12, p2, 12, 0))) goto bad;
            tab[k2] = tab[k];
            tab[k].gen = tab[k].size = 0;
            /* the content still says k: remember it under k2 by rewriting it */
            if ((r = vfs_open_mode("/", p2, 12, C2O_O_WRITE | C2O_O_TRUNC, 0644, &f))) goto bad;
            tab[k2].gen++;
            for (uint32_t j = 0; j < tab[k2].size; j++) b[j] = spat(t, (uint64_t)k2, tab[k2].gen, j);
            struct iobuf io = IOBUF_KERNEL(b);
            long w = vfs_write(f, &io, tab[k2].size);
            vfs_close(f);
            if (w != (long)tab[k2].size) { r = (int)w; goto bad; }
        } else if (op == 6 && tab[k].gen) {
            if ((r = vfs_unlink("/", path, 12))) goto bad;
            tab[k].gen = tab[k].size = 0;
        } else if (op == 7 && tab[k].gen) {               /* truncate down */
            uint32_t size = tab[k].size / 2;
            if ((r = vfs_open("/", path, 12, C2O_O_WRITE, &f))) goto bad;
            r = vfs_ftruncate(f, size);
            vfs_close(f);
            if (r) goto bad;
            tab[k].size = size;
        } else if (op == 8) {
            if ((r = (x >> 50) & 1 ? vfs_sync() : 0)) goto bad;
            if (tab[k].gen) {
                if ((r = vfs_open("/", path, 12, C2O_O_READ, &f))) goto bad;
                r = vfs_fsync(f, 0);
                vfs_close(f);
                if (r) goto bad;
            }
        } else if (op == 9) {                             /* list our directory: the table's names */
            if ((r = vfs_open("/", dir, 9, C2O_O_READ, &f))) goto bad;
            struct c2o_dirent e;
            int n = 0, want = 0;
            while ((r = vfs_readdir(f, &e)) == 1) n++;
            vfs_close(f);
            for (int j = 0; j < SFILES; j++) want += tab[j].gen != 0;
            if (r || n != want) { r = r ? r : -2000 - n; goto bad; }
        }
        __atomic_add_fetch(&stress_ops, 1, __ATOMIC_RELAXED);
        continue;
    bad:
        kprintf("c2o: test: disk-c2fs-stress: thread %lu op %d (kind %d, file %d): %d\n", (unsigned long)t, i, op, k, r);
        stress_bad = 1;
    }
    kfree(b);
    return 0;
}

static void c2fs_stress(void) {
    struct thread *th[ST];
    for (int i = 0; i < ST; i++)
        if (!(th[i] = thread_create("c2fs stress", stress_worker, (void *)(uintptr_t)i, THREAD_ANY_CPU))) FAIL("thread");
    for (int i = 0; i < ST; i++) thread_join(th[i], 0);
    if (stress_bad) FAIL("disk-c2fs-stress: a thread failed");
    kprintf("c2o: test: disk-c2fs-stress: %d threads, %lu changes and checks through the VFS, every file as its thread left it\n",
            ST, (unsigned long)stress_ops);
}

/* Fill the volume: ENOSPC, not EIO; still read-write; the space comes back. */
static void c2fs_full(void) {
    struct c2o_statfs s0, s1, s2;
    if (vfs_statfs("/", "/data", 5, &s0) || vfs_mkdir("/", "/data/full", 10)) FAIL("full: setup");
    uint8_t *b = kmalloc(65536);
    if (!b) FAIL("full: memory");
    memset(b, 0x5a, 65536);
    struct iobuf io = IOBUF_KERNEL(b);
    char path[24] = "/data/full/f000";
    int files = 0, err = 0;
    uint64_t bytes = 0;
    for (; files < 1000 && !err; files++) {
        path[12] = (char)('0' + files / 100 % 10), path[13] = (char)('0' + files / 10 % 10), path[14] = (char)('0' + files % 10);
        struct file *f;
        int r = vfs_open_mode("/", path, 15, C2O_O_WRITE | C2O_O_CREATE, 0644, &f);
        if (r) { err = r; break; }
        for (int i = 0; i < 32; i++) {                    /* 2 MiB each */
            long w = vfs_write(f, &io, 65536);
            if (w > 0) bytes += (uint64_t)w;
            if (w != 65536) { err = w < 0 ? (int)w : C2O_ENOSPC; break; }
        }
        vfs_close(f);
    }
    if (err != C2O_ENOSPC) FAIL("full: the volume filled with %d, not ENOSPC", err);
    if (vfs_statfs("/", "/data", 5, &s1) || (s1.flags & C2O_FS_RDONLY) || s1.free_bytes > s0.free_bytes / 8)
        FAIL("full: statfs after filling (%lu bytes free, flags %x)", (unsigned long)s1.free_bytes, s1.flags);
    for (int i = 0; i <= files && i < 1000; i++) {
        path[12] = (char)('0' + i / 100 % 10), path[13] = (char)('0' + i / 10 % 10), path[14] = (char)('0' + i % 10);
        int r = vfs_unlink("/", path, 15);
        if (r && r != C2O_ENOENT) FAIL("full: unlink %d: %d", i, r);
    }
    if (vfs_unlink("/", "/data/full", 10)) FAIL("full: rmdir");
    kfree(b);
    c2fs_clean("disk-c2fs-full");
    if (vfs_statfs("/", "/data", 5, &s2) || s2.free_bytes != s0.free_bytes || s2.files != s0.files)
        FAIL("full: %lu bytes free after, %lu before", (unsigned long)s2.free_bytes, (unsigned long)s0.free_bytes);
    kprintf("c2o: test: disk-c2fs-full: %lu MiB written, then ENOSPC; still read-write; all the space back after removing\n",
            (unsigned long)(bytes >> 20));
}

/* Power cuts on c2fs: the crash disk holds a copy of vd0 (a 2 MiB volume).
 * Files are replaced whole (written as t, renamed over dK); after a cut
 * the volume replays clean, each dK is one whole version no older than
 * the last sync, and an open removed file's blocks come back. */
#define CK 6
#define CCUTS 20
static void *cz_alloc(void *c, size_t n) {
    (void)c;
    void *p = kmalloc(n);
    if (p) memset(p, 0, n);
    return p;
}
static void cz_free(void *c, void *p) {
    (void)c;
    kfree(p);
}
static int64_t cz_now(void *c) {
    (void)c;
    return (int64_t)clock_monotonic_ns();
}
static int cz_in(void *c, uint64_t at, void *dst, size_t n) {
    memcpy(dst, (const uint8_t *)c + at, n);
    return 0;
}
static int cz_out(void *c, uint64_t at, const void *src, size_t n) {
    memcpy((uint8_t *)c + at, src, n);
    return 0;
}
static uint32_t c_written[CK], c_durable[CK];

static void crash_verify(struct c2w *w, struct c2ino *root, uint8_t *b, int cut) {
    struct c2fs *fs = c2w_fs(w);
    static char msgs[512];
    int p;
    if (c2w_checkpoint(w) || (p = c2fs_fsck(fs, kmalloc, kfree, msgs, sizeof msgs)))
        FAIL("c2fs crash %d: the volume after the cut: %s", cut, msgs);
    for (int k = 0; k < CK; k++) {
        char nm[3] = { 'd', (char)('0' + k), 0 };
        uint64_t ino;
        uint16_t type;
        int r = c2fs_lookup(fs, &root->in, nm, 2, &ino, &type);
        if (r == C2O_ENOENT && !c_durable[k]) { c_written[k] = 0; continue; }
        struct c2ino *ip;
        if (r || (r = c2w_iget(w, ino, &ip))) FAIL("c2fs crash %d: d%d: %d (synced gen %u)", cut, k, r, c_durable[k]);
        long n = c2fs_read(fs, &ip->in, 0, 65536, cz_out, b);
        uint32_t *h = (uint32_t *)b;
        if (n < 16 || h[0] != 0xC2F5C2F5u || h[1] != (uint32_t)k || h[2] < c_durable[k] || h[2] > c_written[k] ||
            h[3] != (uint32_t)n)
            FAIL("c2fs crash %d: d%d: %ld bytes, gen %u (synced %u, written %u)", cut, k, n, n >= 16 ? h[2] : 0,
                 c_durable[k], c_written[k]);
        for (long i = 16; i < n; i++)
            if (b[i] != spat(9, (uint64_t)k, h[2], (uint64_t)i)) FAIL("c2fs crash %d: d%d torn at %ld", cut, k, i);
        c_written[k] = c_durable[k] = h[2];               /* what survived is the floor now */
        c2w_iput(w, ip);
    }
}

static void c2fs_crash(void) {
    struct blkdev *src = disk(0);
    if (src->sectors != 4096) FAIL("c2fs crash: vd0 should be the 2 MiB volume (%lu sectors)", (unsigned long)src->sectors);
    if (!(xdev = crashdev_new(2 << 20))) FAIL("crash disk");
    uint8_t *b = kmalloc(65536);
    if (!b) FAIL("memory");
    for (uint64_t s = 0; s < 4096; s += 128)
        if (blk_read(src, s, b, 128) || blk_write(xdev, s, b, 128)) FAIL("copy vd0");
    if (blk_flush(xdev)) FAIL("flush");
    struct c2w_env env = { 0, cz_alloc, cz_free, cz_now, 0 };
    uint64_t x = 0x5eed, replays = 0, orphans = 0;
    for (int cut = 0; cut <= CCUTS; cut++) {
        struct bcache *c = bcache_open(xdev, 256);
        struct c2w *w;
        struct c2ino *root;
        int r;
        if (!c) FAIL("cache");
        if ((r = c2w_mount(&w, c, 512, env, 0)) || c2w_readonly(w)) FAIL("c2fs crash %d: mount: %d", cut, r);
        struct c2w_stats st;
        c2w_stats(w, &st);
        replays += st.replayed, orphans += st.orphans_done;
        if ((r = c2w_iget(w, C2FS_ROOT, &root))) FAIL("root: %d", r);
        crash_verify(w, root, b, cut);
        if (cut == CCUTS) {
            c2w_iput(w, root);
            if ((r = c2w_unmount(w))) FAIL("c2fs crash: unmount: %d", r);
            bcache_close(c);
            break;
        }
        /* Work, then a cut somewhere in it. */
        int nops = 10 + (int)(x % 40);
        struct c2ino *held = 0;
        for (int i = 0; i < nops; i++) {
            x ^= x << 13, x ^= x >> 7, x ^= x << 17;
            int k = (int)((x >> 8) % CK);
            uint32_t gen = ++c_written[k], size = 16 + (uint32_t)((x >> 16) % 40000);
            uint32_t *h = (uint32_t *)b;
            h[0] = 0xC2F5C2F5u, h[1] = (uint32_t)k, h[2] = gen, h[3] = size;
            for (uint32_t j = 16; j < size; j++) b[j] = spat(9, (uint64_t)k, gen, j);
            struct c2w_new nw = { C2O_T_FILE, 0644, 0, 0, 0, 0 };
            struct c2ino *ip;
            r = c2w_remove(w, root, "t", 1);
            if (r && r != C2O_ENOENT) FAIL("c2fs crash: remove t: %d", r);
            if ((r = c2w_create(w, root, "t", 1, &nw, &ip))) FAIL("c2fs crash: create: %d", r);
            uint32_t half = size / 2;
            if (c2w_write(w, ip, 0, half, cz_in, b) != (long)half ||
                c2w_write(w, ip, half, size - half, cz_in, b + half) != (long)(size - half))
                FAIL("c2fs crash: write");
            c2w_iput(w, ip);
            char nm[3] = { 'd', (char)('0' + k), 0 };
            if ((r = c2w_rename(w, root, "t", 1, root, nm, 2, 0))) FAIL("c2fs crash: rename: %d", r);
            if ((x >> 40) % 7 == 0) {
                if ((r = c2w_sync(w))) FAIL("c2fs crash: sync: %d", r);
                for (int j = 0; j < CK; j++) c_durable[j] = c_written[j];
            } else if ((x >> 40) % 7 == 1) {
                if ((r = c2w_commit(w))) FAIL("c2fs crash: commit: %d", r);
            }
            if (i == nops / 2 && !held && (x >> 50) % 2 == 0) {
                /* an open file with no names: left for the next mount */
                if ((r = c2w_create(w, root, "o", 1, &nw, &held))) FAIL("c2fs crash: create o: %d", r);
                if (c2w_write(w, held, 0, 30000, cz_in, b) != 30000 || c2w_remove(w, root, "o", 1) || c2w_commit(w))
                    FAIL("c2fs crash: orphan");
            }
        }
        uint32_t pending = crashdev_pending(xdev);
        c2w_abandon(w);                                   /* held inodes go with it: nothing written */
        bcache_close(c);                                  /* dirty buffers die with the power */
        if (crashdev_crash(xdev, 7000 + (uint64_t)cut)) FAIL("crash");
        (void)pending;
    }
    /* Closed cleanly: the read-only reader takes it (no journal, no recovery bit). */
    struct bcache *c = bcache_open(xdev, 256);
    struct c2w *w;
    if (!c || c2w_mount(&w, c, 512, env, 0)) FAIL("c2fs crash: the last mount");
    struct c2w_stats st;
    c2w_stats(w, &st);
    if (st.replayed || st.orphans_done) FAIL("c2fs crash: a clean volume replayed %lu", (unsigned long)st.replayed);
    c2w_unmount(w);
    bcache_close(c);
    crashdev_free(xdev);
    kfree(b);
    if (!replays || !orphans) FAIL("c2fs crash: %lu replays, %lu orphans: the cuts missed", (unsigned long)replays, (unsigned long)orphans);
    kprintf("c2o: test: disk-c2fs-crash: %d power cuts: every volume replayed clean (%lu transactions, %lu orphans finished), "
            "every file one whole version no older than its sync\n",
            CCUTS, (unsigned long)replays, (unsigned long)orphans);
}


/* Kernel stack tables are made the first time a range of stack slots is
 * used and stay (see ktest_k11a.c): made here first, so the page count
 * sees only what the test takes and gives back. */
static int nap(void *arg) {
    (void)arg;
    thread_sleep_ms(20);
    return 0;
}


/* ---- D6: /data at boot, mount and umount, packs that survive a reboot ---- */
struct typing { const char *const *lines; int n; int delay_ms; };

static int typist(void *arg) {
    struct typing *ty = arg;
    for (int i = 0; i < ty->n; i++) {
        thread_sleep_ms((uint64_t)ty->delay_ms);
        for (const char *c = ty->lines[i]; *c; c++) console_input(*c);
    }
    return 0;
}

/* /bin/sh as init (as at a real boot) with these lines typed into it. */
static void typed_init(const char *const *lines, int n) {
    struct typing ty = { lines, n, 400 };
    struct thread *t = thread_create("typist", typist, &ty, THREAD_ANY_CPU);
    if (!t) FAIL("typist thread");
    run_init();
    if (thread_join(t, 0)) FAIL("join typist");
}

#define S(p) (p), strlen(p)
static char *read_text(const char *path) {
    void *buf;
    size_t len;
    int r = vfs_read_file("/", S(path), 65536, &buf, &len);
    if (r) FAIL("read %s: %d", path, r);
    char *t = kmalloc(len + 1);
    if (!t) FAIL("memory for %s", path);
    memcpy(t, buf, len);
    t[len] = 0;
    kfree(buf);
    return t;
}
static int has(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++)
        if (!strncmp(p, needle, n)) return 1;
    return 0;
}
static void mounts_have(const char *line, int want) {
    char *t = read_text("/dev/mounts");
    int got = has(t, line);
    kfree(t);
    if (got != want) FAIL("/dev/mounts %s \"%s\"", want ? "lacks" : "still has", line);
}
static void expect(int got, int want, const char *what) {
    if (got != want) FAIL("%s: %d, want %d", what, got, want);
}
static int um(const char *path) { return vfs_umount("/", S(path), 0); }
static int mnt(const char *src, const char *path, unsigned flags) {
    return disk_mount("/", S(src), S(path), C2O_FSK_C2FS, flags);
}

static void mnt_df(void) {
    mounts_have("/ ram ram rw\n", 1);
    mounts_have("/dev dev dev rw\n", 1);
    mounts_have("/data c2fs /dev/vd0p4 rw\n", 1);
    char t[32];
    long n = vfs_readlink("/", S("/packs"), t, sizeof t);
    if (n != 11 || memcmp(t, "/data/packs", 11)) FAIL("/packs isn't a link to /data/packs (%ld)", n);
    static const char *const script[] = { "df\r", "mount\r", "sync\r", "df /data /nope\r", "exit\r" };
    typed_init(script, sizeof script / sizeof script[0]);
    kprintf("c2o: test: disk-mnt-df: /data mounted at boot, /packs on it, df and mount show it\n");
}

static void mnt_busy(void) {
    struct file *f;
    expect(um("/data"), C2O_EBUSY, "umount while the packs live there");
    disk_unpin();
    if (vfs_open_mode("/", S("/data/f"), C2O_O_WRITE | C2O_O_CREATE, 0644, &f)) FAIL("create /data/f");
    expect(um("/data"), C2O_EBUSY, "umount with a file open");
    vfs_close(f);
    /* Something mounted below it (a ramfs; its path has a space: escaped). */
    if (vfs_mkdir("/", S("/data/a b")) || vfs_mount_ram("/data/a b", 0)) FAIL("ramfs at /data/a b");
    mounts_have("/data/a\\040b ram ram rw\n", 1);
    expect(um("/data"), C2O_EBUSY, "umount with a mount below");
    if (vfs_open_mode("/", S("/data/a b/x"), C2O_O_WRITE | C2O_O_CREATE, 0644, &f)) FAIL("create in the ramfs");
    vfs_close(f);
    expect(um("/data/a b"), C2O_EBUSY, "umount a ramfs that isn't empty");
    if (vfs_unlink("/", S("/data/a b/x"))) FAIL("unlink in the ramfs");
    expect(um("/data/a b"), 0, "umount the empty ramfs");
    for (int i = 0; i < 2 * VFS_MOUNTS; i++) {               /* a freed slot is used again: the table never fills */
        if (vfs_mount_ram("/data/a b", 0)) FAIL("ramfs mount %d after unmounts", i);
        expect(um("/data/a b"), 0, "umount a ramfs again");
    }
    mounts_have("/data/a\\040b", 0);
    if (vfs_unlink("/", S("/data/a b"))) FAIL("rmdir /data/a b");
    /* What can't be unmounted. */
    expect(um("/"), C2O_EBUSY, "umount /");
    expect(um("/dev"), C2O_EINVAL, "umount /dev");
    expect(um("/nope"), C2O_ENOENT, "umount a missing path");
    expect(um("/data/f"), C2O_EINVAL, "umount a file");
    expect(vfs_umount("/", S("/data"), 1), C2O_EINVAL, "umount flags");
    /* Away and back: every page returns. */
    uint64_t pages = pmm_free_pages();
    expect(um("/data"), 0, "umount /data");
    mounts_have("/data c2fs", 0);
    struct c2o_statfs st;
    if (vfs_statfs("/", S("/data"), &st) || st.kind != C2O_FSK_RAM) FAIL("/data after umount isn't the ramfs dir");
    if (pmm_free_pages() <= pages) FAIL("umount gave no pages back");
    uint64_t gone = pmm_free_pages();
    expect(mnt("/dev/vd0p4", "/data", 0), 0, "mount again");
    if (vfs_mkdir("/", S("/data2"))) FAIL("mkdir /data2");
    expect(mnt("/dev/vd0p4", "/data2", 0), C2O_EBUSY, "the same device twice");
    expect(mnt("/dev/vd0", "/data2", 0), C2O_EBUSY, "the disk of a mounted partition");
    expect(vfs_open("/", S("/dev/vd0p4"), C2O_O_WRITE, &f), C2O_EBUSY, "writing a mounted device");
    expect(vfs_open("/", S("/dev/vd0"), C2O_O_WRITE, &f), C2O_EBUSY, "writing the disk of a mounted partition");
    if (vfs_open("/", S("/dev/vd0p3"), C2O_O_WRITE, &f)) FAIL("writing another partition");
    expect(mnt("/dev/vd0p3", "/data2", 0), C2O_EBUSY, "mounting an open device");
    vfs_close(f);
    expect(mnt("/dev/vd0p3", "/data2", 0), C2O_EIO, "a partition with no c2fs on it");
    if (vfs_open("/", S("/dev/vd0p3"), C2O_O_WRITE, &f)) FAIL("a failed mount kept its claim");
    vfs_close(f);
    expect(mnt("/bin/sh", "/data2", 0), C2O_EINVAL, "a file as the source");
    expect(mnt("/dev/vd9", "/data2", 0), C2O_ENOENT, "a missing source");
    expect(mnt("/dev/vd0p3", "/nope", 0), C2O_ENOENT, "a missing directory");
    expect(mnt("/dev/vd0p3", "/data/f", 0), C2O_ENOTDIR, "a file as the directory");
    expect(disk_mount("/", S("/dev/vd0p3"), S("/data2"), C2O_FSK_9P, 0), C2O_EINVAL, "kind 9p");
    expect(mnt("/dev/vd0p3", "/data2", 2), C2O_EINVAL, "mount flags");
    if (vfs_stat("/", S("/data/f"), &(struct c2o_stat){ 0 })) FAIL("/data/f after the remount");
    expect(um("/data"), 0, "umount again");
    if (pmm_free_pages() != gone) FAIL("a mount and unmount kept %ld pages", (long)(gone - pmm_free_pages()));
    kprintf("c2o: test: disk-mnt-busy: a mount and unmount give every page back\n");
    /* Read-only. */
    expect(mnt("/dev/vd0p4", "/data", C2O_MOUNT_RDONLY), 0, "mount read-only");
    mounts_have("/data c2fs /dev/vd0p4 ro\n", 1);
    if (vfs_statfs("/", S("/data"), &st) || !(st.flags & C2O_FS_RDONLY)) FAIL("statfs of a read-only mount");
    expect(vfs_open_mode("/", S("/data/g"), C2O_O_WRITE | C2O_O_CREATE, 0644, &f), C2O_EROFS, "create read-only");
    expect(um("/data"), 0, "umount the read-only mount");
    expect(mnt("/dev/vd0p4", "/data", 0), 0, "mount for the end");
    if (vfs_unlink("/", S("/data2"))) FAIL("rmdir /data2");
    c2fs_clean("disk-mnt-busy");
    kprintf("c2o: test: disk-mnt-busy: open files and mounts below keep a mount; / and devfs stay\n");
}

static void mnt_cmds(void) {
    static const char *const script[] = {
        "mount\r", "mkdir /data\r", "mount /dev/vd0p4 /data\r", "mount /dev/vd0p4 /data\r", "echo note-kept-d6 > /data/note\r",
        "umount /data\r", "ls /data\r", "mount -r /dev/vd0p4 /data\r", "cat /data/note\r", "echo x > /data/n2\r",
        "umount /\r", "sync\r", "df /data\r", "mount /dev/vd0p4\r", "exit\r",
    };
    typed_init(script, sizeof script / sizeof script[0]);
    mounts_have("/data c2fs /dev/vd0p4 ro\n", 1);
    char *t = read_text("/data/note");
    if (!t || strcmp(t, "note-kept-d6\n")) FAIL("/data/note after umount and mount: \"%s\"", t ? t : "(none)");
    kfree(t);
    kprintf("c2o: test: disk-mnt-cmds: the note came back\n");
    expect(um("/data"), 0, "umount after the shell");
    kprintf("c2o: test: disk-mnt-cmds ok\n");
}

static void pk_saved(const char *name, int want) {
    char path[64] = "/data/packs/.store/";
    size_t l = strlen(path), n = strlen(name);
    memcpy(path + l, name, n);
    memcpy(path + l + n, ".c2pack", 8);
    struct c2o_stat st;
    int r = vfs_stat("/", S(path), &st);
    if (want ? r != 0 : r != C2O_ENOENT) FAIL("%s %s (%d)", path, want ? "missing" : "still there", r);
}
static void pk_serials(void) {
    char *t = read_text("/data/packs/.serials");
    int ok = has(t, "pktest 2\n") && has(t, "pkdep 1\n");
    kfree(t);
    if (!ok) FAIL("/data/packs/.serials lacks a serial");
}

/* A whole file written from the kernel (truncated first). */
static void put_file(const char *path, const void *data, size_t len) {
    struct file *f;
    if (vfs_open_mode("/", S(path), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, 0644, &f)) FAIL("create %s", path);
    struct iobuf io = IOBUF_KERNEL(data);
    if (vfs_write(f, &io, len) != (long)len) FAIL("write %s", path);
    vfs_close(f);
}

static void pk(int boot) {
    if (boot == 1) {
        static const char *const script[] = {
            "hub install /share/packs/pktest-2.c2pack\r", "hub install /share/packs/pkdep.c2pack\r", "hub list\r",
            "/packs/pktest/bin/pktest\r", "exit\r",
        };
        typed_init(script, sizeof script / sizeof script[0]);
        pk_saved("pktest", 1);
        pk_saved("pkdep", 1);
        pk_serials();
        struct c2o_stat st;
        if (vfs_stat("/", S("/data/packs/pkdep/share/dep.txt"), &st)) FAIL("pkdep's file isn't on /data");
        kprintf("c2o: test: disk-pk-1: two packs saved on /data\n");
    } else if (boot == 2) {
        static const char *const script[] = { "hub list\r", "/packs/pktest/bin/pktest\r", "hub remove pkdep\r", "exit\r" };
        typed_init(script, sizeof script / sizeof script[0]);
        pk_saved("pkdep", 0);
        pk_saved("pktest", 1);
        pk_serials();
        kprintf("c2o: test: disk-pk-2: both packs came back; pkdep removed\n");
        /* For the next boot: a store file under another pack's name, a tree
         * no kept pack owns, and hostile lines in the serials. */
        void *buf;
        size_t len;
        if (vfs_read_file("/", S("/data/packs/.store/pktest.c2pack"), 4 << 20, &buf, &len)) FAIL("read pktest's store");
        put_file("/data/packs/.store/other.c2pack", buf, len);
        kfree(buf);
        if (vfs_mkdir("/", S("/data/packs/ghost")) || vfs_mkdir("/", S("/data/packs/ghost/bin"))) FAIL("mkdir ghost");
        put_file("/data/packs/ghost/bin/x", "#!", 2);
        char *t = read_text("/data/packs/.serials");
        static const char junk[] = "bad\n x 1\nzz 99999999999999999999999\npkdep 1x\n\n \npkdep\n";
        size_t tl = strlen(t);
        char *all = kmalloc(tl + sizeof junk);
        if (!all) FAIL("memory");
        memcpy(all, junk, sizeof junk - 1);
        memcpy(all + sizeof junk - 1, t, tl);
        put_file("/data/packs/.serials", all, tl + sizeof junk - 1);
        kfree(all);
        kfree(t);
    } else {
        struct c2o_packinfo info[PACK_MAX];
        int n = pack_list(info, PACK_MAX), dep = 0;
        for (int i = 0; i < n; i++)
            if (!strcmp(info[i].name, "pkdep")) dep = !info[i].installed && info[i].serial == 1;
        if (!dep) FAIL("pkdep's serial wasn't remembered");
        struct c2o_stat st;
        if (!vfs_stat("/", S("/data/packs/ghost"), &st)) FAIL("a tree no pack owns stayed");
        if (!vfs_stat("/", S("/data/packs/.store/other.c2pack"), &st) ||
            vfs_stat("/", S("/data/packs/.store/other.refused"), &st))
            FAIL("a store file under another pack's name wasn't set aside");
        for (int i = 0; i < n; i++)
            if (!strcmp(info[i].name, "other") || !strcmp(info[i].name, "zz") || !strcmp(info[i].name, "bad"))
                FAIL("pack %s known after a bad store or serials line", info[i].name);
        kprintf("c2o: test: disk-pk-3: pkdep's serial 1 is remembered though it was removed\n");
        static const char *const script[] = {
            "hub list\r", "hub remove pktest\r", "hub install /share/packs/pktest-1.c2pack\r", "exit\r",
        };
        typed_init(script, sizeof script / sizeof script[0]);
        pk_saved("pktest", 0);
        kprintf("c2o: test: disk-pk-3: an older pack stays refused after a reboot\n");
    }
}

void ktest_disk(const char *name) {
    struct thread *warm[WORKERS_MAX + 4];
    for (int i = 0; i < WORKERS_MAX + 4; i++)
        if (!(warm[i] = thread_create("warm", nap, 0, THREAD_ANY_CPU))) FAIL("warm-up thread %d", i);
    for (int i = 0; i < WORKERS_MAX + 4; i++) thread_join(warm[i], 0);
    /* A mount stays (its cache too): made before the pages are counted. */
    if (!strncmp(name, "disk-c2fs-", 10) && strcmp(name, "disk-c2fs-crash")) {
        int r = rw_name(name) ? c2fs_mount(data_dev(), "/data", 0) : c2fs_mount_ro(data_dev(), "/data");
        if (r) FAIL("mount /data: %d", r);
    }
    int d6 = !strncmp(name, "disk-mnt-", 9) || !strncmp(name, "disk-pk-", 8);
    if (d6) {
        int want = strcmp(name, "disk-mnt-cmds") != 0;          /* that one boots with c2o.data=none */
        if (disk_boot() != want) FAIL("/data %smounted at boot", want ? "not " : "");
        if (!strncmp(name, "disk-pk-", 8)) {                   /* the K7 tests' warm-up: pack pages come and go */
            process_reap_kernel_children();
        }
    }
    uint64_t free0 = pmm_free_pages();
    if (!strcmp(name, "disk-none")) {
        struct c2o_stat st;
        if (blk_count() || vfs_stat("/", "/dev/vd0", 8, &st) != C2O_ENOENT) FAIL("a disk where none was given");
        kprintf("c2o: test: disk-none: no block devices, no /dev/vd0\n");
    } else if (!strcmp(name, "disk-write")) {
        write_pattern(disk(0), SEED);
        kprintf("c2o: test: disk-write: first MiB and last 64 KiB written and flushed\n");
    } else if (!strcmp(name, "disk-read")) {
        check_pattern(disk(0), SEED, "the last boot's pattern");
        kprintf("c2o: test: disk-read: the last boot's pattern is intact\n");
    } else if (!strcmp(name, "disk-rw")) {
        struct blkdev *d = disk(0);
        write_pattern(d, SEED + 1);
        check_pattern(d, SEED + 1, "pattern");
        round_trips(d);
        stress("disk-stress", WORKERS);
        shared_offset();
        devctl_flush();
        run_user(0);
    } else if (!strcmp(name, "disk-9p-rw")) {
        run_hosttest(0);
        host_threads();
        host_appends();
    } else if (!strcmp(name, "disk-9p-two")) {
        struct c2o_stat a, b;
        if (vfs_stat("/", "/host/hello.txt", 15, &a) || vfs_stat("/", "/host1/other.txt", 16, &b) || b.size != 14 ||
            vfs_stat("/", "/host/other.txt", 15, &a) != C2O_ENOENT)
            FAIL("two shares");
        kprintf("c2o: test: disk-9p-two: /host and /host1 are two folders\n");
    } else if (!strcmp(name, "disk-9p-ro")) {
        run_hosttest("ro");
    } else if (!strcmp(name, "disk-9p-none")) {
        struct c2o_stat st;
        if (vfs_stat("/", "/host", 5, &st) != C2O_ENOENT) FAIL("/host without a share");
        kprintf("c2o: test: disk-9p-none: no share, no /host\n");
    } else if (!strcmp(name, "disk-cache")) {
        cache_test();
    } else if (!strcmp(name, "disk-crash")) {
        crash_test();
    } else if (!strcmp(name, "disk-timeout")) {
        timeout_test();
    } else if (!strcmp(name, "disk-c2fs-ro")) {
        run_c2fstest(0);
    } else if (!strcmp(name, "disk-c2fs-fold")) {
        run_c2fstest("fold");
    } else if (!strcmp(name, "disk-c2fs-badino")) {
        run_c2fstest("badino");
    } else if (!strcmp(name, "disk-c2fs-rw")) {
        run_prog("c2fsrw", 0);
        c2fs_clean(name);
    } else if (!strcmp(name, "disk-c2fs-again")) {
        run_prog("c2fsrw", "again");
        c2fs_clean(name);
    } else if (!strcmp(name, "disk-c2fs-dirty")) {
        run_prog("c2fsrw", "dirty");
        kprintf("c2o: test: disk-c2fs-dirty: powering off without closing the volume\n");
        psci_system_off();
    } else if (!strcmp(name, "disk-c2fs-replayed")) {
        run_prog("c2fsrw", "replayed");
        c2fs_clean(name);
    } else if (!strcmp(name, "disk-c2fs-stress")) {
        c2fs_stress();
        c2fs_clean(name);
    } else if (!strcmp(name, "disk-c2fs-full")) {
        c2fs_full();
    } else if (!strcmp(name, "disk-c2fs-crash")) {
        c2fs_crash();
    } else if (!strcmp(name, "disk-mnt-df")) {
        mnt_df();
    } else if (!strcmp(name, "disk-mnt-busy")) {
        mnt_busy();
    } else if (!strcmp(name, "disk-mnt-cmds")) {
        mnt_cmds();
    } else if (!strcmp(name, "disk-pk-1")) {
        pk(1);
    } else if (!strcmp(name, "disk-pk-2")) {
        pk(2);
    } else if (!strcmp(name, "disk-pk-3")) {
        pk(3);
    } else if (!strcmp(name, "disk-gpt-backup")) {
        gpt_parts();
    } else if (!strcmp(name, "disk-gpt-gap")) {
        struct blkdev *p3 = blk_count() == 3 ? by_name("vd0p3") : 0;
        for (int i = 0; i < blk_count(); i++)
            if (!strcmp(blk_get(i)->name, "vd0p2")) FAIL("an empty slot became a device");
        if (!p3 || p3->part != 3) FAIL("slot 3 after an empty slot 2");
        kprintf("c2o: test: disk-gpt-gap: an empty slot keeps the numbers after it\n");
    } else if (!strcmp(name, "disk-gpt-ro")) {
        void *b = get(0);
        struct blkdev *p4 = blk_count() == 6 ? by_name("vd0p4") : 0;
        if (!p4 || !p4->ro || blk_write(p4, 0, b, 1) != C2O_EROFS || blk_read(p4, 0, b, 1)) FAIL("a read-only disk's partition");
        put(b, 0);
        kprintf("c2o: test: disk-gpt-ro: partitions of a read-only disk are read-only\n");
    } else if (!strcmp(name, "disk-gpt-bad")) {
        if (blk_count() != 1) FAIL("%d block devices from a damaged table", blk_count());
        kprintf("c2o: test: disk-gpt-bad: a damaged table gives the whole disk only\n");
    } else if (!strcmp(name, "disk-gpt-ok")) {
        gpt_parts();
    } else if (!strcmp(name, "disk-ioerr")) {
        ioerr();
    } else if (!strcmp(name, "disk-pressure")) {
        stress("disk-pressure", WORKERS_MAX);
    } else if (!strcmp(name, "disk-dead")) {
        dead();
    } else if (!strcmp(name, "disk-ro")) {
        struct blkdev *d = disk(0);
        void *b = get(0);
        if (!d->ro || blk_write(d, 0, b, 1) != C2O_EROFS) FAIL("a write on a read-only disk");
        if (blk_read(d, 0, b, 8)) FAIL("a read on a read-only disk");
        if (blk_flush(d)) FAIL("a flush on a read-only disk");
        put(b, 0);
        run_user("ro");
        kprintf("c2o: test: disk-ro: writes refused, reads work\n");
    } else if (!strcmp(name, "disk-two")) {
        if (blk_count() != 2) FAIL("%d disks, want 2", blk_count());
        write_pattern(disk(0), 1);
        write_pattern(disk(1), 2);
        check_pattern(disk(0), 1, "vd0");
        check_pattern(disk(1), 2, "vd1");
        if (disk(0)->sectors == disk(1)->sectors) FAIL("both disks report one size");
        kprintf("c2o: test: disk-two: vd0 and vd1 keep their own data\n");
    } else {
        FAIL("unknown test %s", name);
    }
    process_reap_kernel_children();
    if (process_count()) FAIL("%d processes left", process_count());
    uint64_t now = pmm_free_pages();
    if (!strncmp(name, "disk-pk-", 8) || !strcmp(name, "disk-mnt-df") || !strcmp(name, "disk-mnt-cmds")) {
        /* Packs load modules (their pages stay); the shell's runs keep
         * what init keeps (pack-shell's rule): not counted here. */
        kprintf("c2o: test: %s ok\n", name);
        return;
    }
    if (!strcmp(name, "disk-dead") || !strcmp(name, "disk-timeout")) {
        /* The dead device's queue memory came back too (the reset finished). */
        if (now <= free0) FAIL("%s: the queue memory wasn't given back (%ld)", name, (long)(now - free0));
        kprintf("c2o: test: %s: all pages back, and the queue's\n", name);
        return;
    }
    if (now != free0) FAIL("%s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}
