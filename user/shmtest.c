/* K11a: shared-memory objects between processes. Our own code.
 *   shmtest              every check below (the parent)
 *   shmtest see          child: fd 3 = the object (read-write): see the parent's bytes, answer
 *   shmtest ro-fd        child: fd 3 = a read-only fd: no writable mapping; a write faults
 *   shmtest ro-map       child: fd 3 read-write, mapped read-only: a write faults
 *   shmtest keep         child: fd 3 = an object the parent lets go of before fd 4 (a pipe) says go
 *   shmtest exec         child: maps fd 3 and writes, then execs "shmtest after-exec" (mappings gone, fd kept)
 *   shmtest after-exec   the program exec'd into: fd 3 still reaches the object
 *   shmtest limit        4 threads racing creates: exactly C2O_SHM_PROC_OBJECTS succeed
 *   shmtest stress       5 children x 4 threads mapping, touching, protecting and unmapping
 *                        one object; one child is killed in the middle
 *   shmtest worker ID N  one stress child: N rounds per thread, counted in slot ID*4+thread */
#include "c2o.h"

#define N "shmtest"
#define PG 4096ull
#define R C2O_PROT_READ
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define SH C2O_MAP_SHARED
#define STK (64 * 1024)
#define MAGIC 0x5c2051a7c0ffee11ull

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static volatile uint64_t *map(long fd, uint64_t pages, long prot, uint64_t off) {
    long a = sys_mmap(0, pages * PG, prot, SH, fd, off);
    if (a <= 0) fail(N, "map", a);
    return (volatile uint64_t *)(uintptr_t)a;
}

static struct c2o_vmstats stats(long pid) {
    struct c2o_vmstats st;
    long r = sys_vm_stats(pid, &st);
    if (r) fail(N, "vm_stats", r);
    return st;
}

/* Spawn /bin/shmtest with args (NUL-separated, len bytes), fd 3 = fd and
 * fd 4 = fd4 (-1: closed). */
static long child2(const char *args, size_t len, long fd, long fd4) {
    static const char path[] = "/bin/shmtest";
    int32_t mapfd[5] = { 0, 1, 2, (int32_t)fd, (int32_t)fd4 };
    struct c2o_spawnx_fds rq;
    memset(&rq, 0, sizeof rq);
    rq.x.path = (uint64_t)(uintptr_t)path;
    rq.x.path_len = sizeof path - 1;
    rq.x.args = (uint64_t)(uintptr_t)args;
    rq.x.args_len = len;
    rq.x.flags = C2O_SPAWNX_FDMAP;
    rq.map = (uint64_t)(uintptr_t)mapfd;
    rq.map_len = 5;
    long pid = sys_spawnx(&rq.x);
    if (pid <= 0) fail(N, "spawnx", pid);
    return pid;
}

static long child(const char *args, size_t len, long fd) { return child2(args, len, fd, -1); }

static int wait_for(long pid) {
    int st = 999;
    long r = sys_wait(pid, &st, 0);
    if (r != pid) fail(N, "wait", r);
    return st;
}

/* ---- the parent's checks ---- */

static void refusals(void) {
    long r;
    if ((r = sys_shm_create(0, 0)) != C2O_EINVAL) fail(N, "size 0", r);
    if ((r = sys_shm_create(C2O_SHM_SIZE_MAX + 1, 0)) != C2O_EINVAL) fail(N, "too big", r);
    if ((r = sys_shm_create(~0ull, 0)) != C2O_EINVAL) fail(N, "size ~0", r);
    if ((r = sys_shm_create(PG, 1)) != C2O_EINVAL) fail(N, "unknown flag", r);
    if ((r = sys_shm_restrict(29)) != C2O_EBADF) fail(N, "restrict a closed fd", r);
    if ((r = sys_shm_restrict(1)) != C2O_EINVAL) fail(N, "restrict the console", r);
    long fd = sys_shm_create(4 * PG, 0);
    if (fd < 3) fail(N, "create", fd);
    if ((r = sys_mmap(0, PG, R | C2O_PROT_EXEC, SH, fd, 0)) != C2O_EINVAL) fail(N, "map executable", r);
    if ((r = sys_mmap(0, PG, RW, SH, fd, 0x800)) != C2O_EINVAL) fail(N, "offset not a page", r);
    if ((r = sys_mmap(0, 2 * PG, RW, SH, fd, 3 * PG)) != C2O_EINVAL) fail(N, "past the end", r);
    if ((r = sys_mmap(0, 5 * PG, RW, SH, fd, 0)) != C2O_EINVAL) fail(N, "bigger than the object", r);
    if ((r = sys_mmap(0, PG, RW, SH, fd, ~0ull & ~(PG - 1))) != C2O_EINVAL) fail(N, "offset wraps", r);
    if ((r = sys_mmap(0, PG, RW, SH | C2O_MAP_ANON, fd, 0)) != C2O_EINVAL) fail(N, "shared + anon", r);
    if ((r = sys_mmap(0, PG, RW, SH | C2O_MAP_RESERVE, fd, 0)) != C2O_EINVAL) fail(N, "shared + reserve", r);
    if ((r = sys_mmap(0, PG, RW, SH | C2O_MAP_GUARD, fd, 0)) != C2O_EINVAL) fail(N, "shared + guard", r);
    if ((r = sys_mmap(0, PG, RW, 0, fd, 0)) != C2O_EINVAL) fail(N, "a private copy of an object", r);
    if ((r = sys_mmap(0, PG, RW, SH, 1, 0)) != C2O_EINVAL) fail(N, "the console shared", r);
    if ((r = sys_mmap(0, PG, RW, SH, 29, 0)) != C2O_EBADF) fail(N, "a closed fd shared", r);
    long f = sys_open(P("/bin/shmtest"), C2O_O_READ);
    if ((r = sys_mmap(0, PG, R, SH, f, 0)) != C2O_EINVAL) fail(N, "a file shared", r);
    sys_close(f);
    char b;
    if ((r = sys_read(fd, &b, 1)) != C2O_EINVAL || (r = sys_write(fd, "x", 1)) >= 0) fail(N, "read/write an object", r);
    sys_close(fd);
}

static void basics(void) {
    struct c2o_vmstats s0 = stats(0);
    long fd = sys_shm_create(3 * PG + 5, 0);   /* rounds up to 4 pages */
    if (fd < 3) fail(N, "create", fd);
    struct c2o_stat st;
    if (sys_fstat(fd, &st) || st.type != C2O_T_SHM || st.size != 4 * PG) fail(N, "fstat", (long)st.size);
    if (st.ino >= 0xffff000000000000ull || !st.ino) fail(N, "the id", (long)st.ino);
    volatile uint64_t *a = map(fd, 4, RW, 0);
    volatile uint64_t *b = map(fd, 2, RW, 2 * PG);     /* a second view of pages 2-3 */
    for (int i = 0; i < 4 * 512; i++)
        if (a[i]) fail(N, "a new object isn't zero", i);
    a[2 * 512 + 7] = MAGIC;
    if (b[7] != MAGIC) fail(N, "two views of one page", (long)b[7]);
    b[512 + 3] = 42;
    if (a[3 * 512 + 3] != 42) fail(N, "the other way", (long)a[3 * 512 + 3]);
    /* the counters */
    struct c2o_vmstats s1 = stats(0);
    if (s1.shared_bytes - s0.shared_bytes != 6 * PG) fail(N, "shared_bytes", (long)(s1.shared_bytes - s0.shared_bytes));
    if (s1.shared_pages - s0.shared_pages != 6) fail(N, "shared_pages", (long)(s1.shared_pages - s0.shared_pages));
    if (s1.owned_objects != s0.owned_objects + 1 || s1.owned_bytes != s0.owned_bytes + 4 * PG)
        fail(N, "owned", (long)s1.owned_objects);
    if (s1.all_objects < 1 || s1.all_pages < 4) fail(N, "machine totals", (long)s1.all_objects);
    long r;
    if ((r = sys_vm_stats(999999, &s1)) != C2O_ESRCH) fail(N, "vm_stats of no process", r);
    if ((r = sys_vm_stats(0, (struct c2o_vmstats *)0x10)) != C2O_EFAULT) fail(N, "vm_stats to a bad pointer", r);
    /* protection: down and back, never X */
    if (sys_mprotect((uint64_t)(uintptr_t)a, PG, R)) fail(N, "mprotect R", 0);
    if (sys_mprotect((uint64_t)(uintptr_t)a, PG, RW)) fail(N, "mprotect RW", 0);
    if ((r = sys_mprotect((uint64_t)(uintptr_t)a, PG, R | C2O_PROT_EXEC)) != C2O_EINVAL) fail(N, "mprotect X", r);
    /* a read-only fd: read-only mappings only, and it can't be widened */
    long ro = sys_shm_restrict(fd);
    if (ro < 3 || ro == fd) fail(N, "restrict", ro);
    if (sys_fstat(ro, &st) || st.type != C2O_T_SHM || st.size != 4 * PG) fail(N, "fstat ro", 0);
    if ((r = sys_mmap(0, PG, RW, SH, ro, 0)) != C2O_EBADF) fail(N, "writable from a read-only fd", r);
    volatile uint64_t *c = map(ro, 4, R, 0);
    if (c[2 * 512 + 7] != MAGIC) fail(N, "read-only view", 0);
    if ((r = sys_mprotect((uint64_t)(uintptr_t)c, PG, RW)) != C2O_EINVAL) fail(N, "widen a read-only view", r);
    long ro2 = sys_shm_restrict(ro);   /* from a read-only one too */
    if (ro2 < 3) fail(N, "restrict ro", ro2);
    sys_close(ro2);
    /* read() into shared memory (a kernel copy into the object) */
    long f = sys_open(P("/bin/shmtest"), C2O_O_READ);
    if ((r = sys_read(f, (void *)(uintptr_t)(a + 512), 16)) != 16) fail(N, "read into shared memory", r);
    if (((volatile uint8_t *)(c + 512))[1] != 'E' || c[512] != a[512]) fail(N, "read seen in the other view", 0);
    sys_close(f);
    /* closing every fd keeps the mappings (and the object) */
    sys_close(fd);
    sys_close(ro);
    a[0] = 1;
    if (c[0] != 1) fail(N, "after close", 0);
    sys_munmap((uint64_t)(uintptr_t)a, 4 * PG);
    sys_munmap((uint64_t)(uintptr_t)b, 2 * PG);
    struct c2o_vmstats s2 = stats(0);
    if (s2.owned_objects != s0.owned_objects + 1) fail(N, "one mapping keeps it", 0);
    sys_munmap((uint64_t)(uintptr_t)c, 4 * PG);
    s2 = stats(0);
    if (s2.owned_objects != s0.owned_objects || s2.shared_pages != s0.shared_pages || s2.shared_bytes != s0.shared_bytes)
        fail(N, "everything let go", (long)s2.owned_objects);
    print("c2o: user: shmtest: create, map, views, read-only fds, counters, refusals ok\n");
}

/* Mapping over shared ranges, partial unmaps, a full fd table, exec with
 * shared mappings live. */
static void edges(void) {
    struct c2o_vmstats s0 = stats(0);
    long fd = sys_shm_create(8 * PG, 0), fd2 = sys_shm_create(2 * PG, 0);
    if (fd < 3 || fd2 < 3) fail(N, "create", fd);
    volatile uint64_t *a = map(fd, 8, RW, 0);
    for (int i = 0; i < 8; i++) a[512 * i] = 100 + (uint64_t)i;
    /* unmap the middle of a touched mapping: the rest stays, the pages stay */
    if (sys_munmap((uint64_t)(uintptr_t)(a + 512 * 3), 2 * PG)) fail(N, "partial unmap", 0);
    if (a[512 * 2] != 102 || a[512 * 5] != 105) fail(N, "around the hole", 0);
    /* FIXED over shared pages: pages 6-7 now show the other object */
    long r = sys_mmap((uint64_t)(uintptr_t)(a + 512 * 6), 2 * PG, RW, SH | C2O_MAP_FIXED, fd2, 0);
    if (r != (long)(uintptr_t)(a + 512 * 6)) fail(N, "FIXED over shared", r);
    if (a[512 * 6] != 0) fail(N, "the new object shows", (long)a[512 * 6]);
    a[512 * 6] = 7;
    volatile uint64_t *b = map(fd, 8, R, 0);
    if (b[512 * 6] != 106 || b[512 * 3] != 103) fail(N, "the old object kept its bytes", (long)b[512 * 6]);
    /* the hole filled again, with NOREPLACE */
    if ((r = sys_mmap((uint64_t)(uintptr_t)(a + 512 * 3), 2 * PG, RW, SH | C2O_MAP_NOREPLACE, fd, 3 * PG)) < 0)
        fail(N, "map into the hole", r);
    if (a[512 * 3] != 103) fail(N, "the hole shows the object again", 0);
    /* a full fd table: create and restrict fail with EMFILE and leave no object */
    long fds[C2O_FD_MAX];
    int n = 0;
    while (n < C2O_FD_MAX && (fds[n] = sys_dup2(0, -1)) >= 0) n++;
    struct c2o_vmstats s1 = stats(0);
    if ((r = sys_shm_create(PG, 0)) != C2O_EMFILE) fail(N, "create with no fd free", r);
    if ((r = sys_shm_restrict(fd)) != C2O_EMFILE) fail(N, "restrict with no fd free", r);
    struct c2o_vmstats s2 = stats(0);
    if (s2.owned_objects != s1.owned_objects || s2.all_objects != s1.all_objects) fail(N, "EMFILE left an object", 0);
    while (n) sys_close(fds[--n]);
    /* exec with shared mappings live: they go, the fd (passed) keeps the object */
    int st = wait_for(child("shmtest\0exec", 13, fd));
    if (st != 0) fail(N, "exec child", st);
    if (a[512 * 1] != 0xe1 || a[512 * 2] != 0xe2) fail(N, "written before and after exec", (long)a[512]);
    sys_close(fd);
    sys_close(fd2);
    sys_munmap((uint64_t)(uintptr_t)a, 8 * PG);
    sys_munmap((uint64_t)(uintptr_t)b, 8 * PG);
    s2 = stats(0);
    if (s2.owned_objects != s0.owned_objects || s2.shared_bytes != s0.shared_bytes || s2.shared_pages != s0.shared_pages)
        fail(N, "edges let go", (long)s2.owned_objects);
    print("c2o: user: shmtest: partial unmaps, FIXED over shared pages, a full fd table, exec with shared mappings ok\n");
}

static void between(void) {
    struct c2o_vmstats s0 = stats(0);
    long fd = sys_shm_create(8 * PG, 0);
    if (fd < 3) fail(N, "create", fd);
    volatile uint64_t *a = map(fd, 8, RW, 0);
    a[0] = MAGIC;
    long pid = child("shmtest\0see", 12, fd);
    a[3] = 0x77;   /* after the child started: it must see this too */
    int st = wait_for(pid);
    if (st != 0) fail(N, "the child", st);
    if (a[1] != MAGIC + 1 || a[4] != 0x78) fail(N, "the child's writes", (long)a[1]);
    for (int i = 0; i < 8; i++)
        if (a[512 * i + 100] != (uint64_t)i * 3) fail(N, "the child's pages", i);
    print("c2o: user: shmtest: two processes see each other's writes\n");
    /* read-only: a read-only fd, and a read-only mapping of a writable fd */
    long ro = sys_shm_restrict(fd);
    if ((st = wait_for(child("shmtest\0ro-fd", 14, ro))) != C2O_STATUS_FAULT) fail(N, "ro-fd child", st);
    if ((st = wait_for(child("shmtest\0ro-map", 15, fd))) != C2O_STATUS_FAULT) fail(N, "ro-map child", st);
    if (a[0] != MAGIC || a[5]) fail(N, "a read-only child wrote", (long)a[5]);
    if (a[6] != 1) fail(N, "the ro-map child ran", (long)a[6]);
    sys_close(ro);
    print("c2o: user: shmtest: read-only fds and mappings fault on write\n");
    /* the object outlives the parent's hold of it: the child maps it only
     * after we let go (the pipe says when) */
    a[512 * 5] = MAGIC ^ 5;
    int32_t go[2];
    if (sys_pipe(go)) fail(N, "pipe", 0);
    pid = child2("shmtest\0keep", 13, fd, go[0]);
    sys_close(go[0]);
    struct c2o_vmstats sc = stats(pid);   /* another process's counters */
    if (sc.owned_objects != 0) fail(N, "the child owns nothing", (long)sc.owned_objects);
    sys_close(fd);
    sys_munmap((uint64_t)(uintptr_t)a, 8 * PG);
    struct c2o_vmstats s1 = stats(0);
    if (s1.shared_bytes != s0.shared_bytes) fail(N, "unmapped", 0);
    if (s1.owned_objects != s0.owned_objects + 1) fail(N, "the child's fd keeps it", (long)s1.owned_objects);
    if (sys_write(go[1], "g", 1) != 1) fail(N, "go", 0);
    sys_close(go[1]);
    if ((st = wait_for(pid)) != 0) fail(N, "keep child", st);
    s1 = stats(0);
    if (s1.owned_objects != s0.owned_objects || s1.all_objects != s0.all_objects) fail(N, "the object went", (long)s1.all_objects);
    print("c2o: user: shmtest: an object lives while any process holds it, then goes\n");
}

static int see(void) {
    volatile uint64_t *a = map(3, 8, RW, 0);
    if (a[0] != MAGIC) return 2;
    a[1] = MAGIC + 1;
    for (long spins = 0; a[3] != 0x77; spins++) {
        if (spins > 2000000) return 3;
        sys_yield();
    }
    a[4] = 0x78;
    for (int i = 0; i < 8; i++) a[512 * i + 100] = (uint64_t)i * 3;
    struct c2o_vmstats s = stats(0);
    if (s.shared_pages != 8 || s.shared_bytes != 8 * PG || s.owned_objects != 0) return 4;
    return 0;
}

static int ro_fd(void) {
    if (sys_mmap(0, PG, RW, SH, 3, 0) != C2O_EBADF) return 2;
    volatile uint64_t *a = map(3, 8, R, 0);
    if (a[0] != MAGIC) return 3;   /* a read works */
    struct c2o_vmstats s = stats(0);
    if (s.shared_pages != 1) return 4;
    a[5] = 1;   /* the write must fault (status C2O_STATUS_FAULT, not 5) */
    return 5;
}

static int ro_map(void) {
    volatile uint64_t *w = map(3, 8, RW, 0);
    w[6] += 1;   /* it ran (through a writable view, gone before the read-only one) */
    sys_munmap((uint64_t)(uintptr_t)w, 8 * PG);
    volatile uint64_t *a = map(3, 8, R, 0);
    if (a[0] != MAGIC) return 3;
    a[5] = 1;
    return 5;
}

static int keep(void) {
    struct c2o_stat st;
    if (sys_fstat(3, &st) || st.type != C2O_T_SHM || st.size != 8 * PG) return 2;
    char g;
    if (sys_read(4, &g, 1) != 1) return 4;   /* the parent has let go: our fd is all that holds it */
    volatile uint64_t *a = map(3, 8, RW, 0);
    if (a[512 * 5] != (MAGIC ^ 5)) return 3;
    a[0] = 0;
    return 0;
}

static int exec_child(void) {
    volatile uint64_t *a = map(3, 8, RW, 0);
    a[512 * 1] = 0xe1;
    static const char *const argv[] = { "shmtest", "after-exec", 0 };
    long r = execv("/bin/shmtest", argv);
    return 10 + (int)(r < 0 ? -r : r);
}

static int after_exec(void) {
    struct c2o_vmstats s = stats(0);
    if (s.shared_bytes || s.shared_pages) return 2;   /* the old program's mappings went with it */
    volatile uint64_t *a = map(3, 8, RW, 0);
    if (a[512 * 1] != 0xe1) return 3;
    a[512 * 2] = 0xe2;
    return 0;
}

/* ---- racing creates against the per-process limit ---- */
enum { THREADS_L = 4 };
static uint8_t lstacks[THREADS_L][STK] __attribute__((aligned(16)));
static volatile long made;

/* Create, map, close as fast as possible until the limit says no. */
static int creator(void *arg) {
    (void)arg;
    for (;;) {
        long fd = sys_shm_create(PG, 0);
        if (fd == C2O_EAGAIN) return 0;
        if (fd == C2O_EMFILE) {
            sys_yield();
            continue;
        }
        if (fd < 0) return 1;
        if (sys_mmap(0, PG, RW, SH, fd, 0) < 0) return 2;
        sys_close(fd);
        __atomic_fetch_add(&made, 1, __ATOMIC_RELAXED);
    }
}

static int limit(void) {
    struct c2o_vmstats s0 = stats(0);
    long tid[THREADS_L];
    for (long t = 0; t < THREADS_L; t++)
        if ((tid[t] = thread_start(creator, 0, lstacks[t], STK, 0, 0, 0)) < 0) return 2;
    for (long t = 0; t < THREADS_L; t++) {
        uint32_t v = 99;
        if (sys_thread_join(tid[t], &v, 0) != tid[t] || v) return 3;
    }
    struct c2o_vmstats s1 = stats(0);
    if (made != C2O_SHM_PROC_OBJECTS || s1.owned_objects != C2O_SHM_PROC_OBJECTS) return 4;
    if (s1.owned_bytes != C2O_SHM_PROC_OBJECTS * PG || s1.shared_bytes - s0.shared_bytes != C2O_SHM_PROC_OBJECTS * PG) return 5;
    return 0;   /* the mappings go with the process */
}

/* ---- stress ---- */
enum { THREADS = 4, WORKERS = 5, OBJ_PAGES = 16 };
static long rounds;
static int worker_id;
static uint8_t stacks[THREADS][STK] __attribute__((aligned(16)));

/* Each round: a view of the whole object to count in, and a second view at
 * a random offset that is written, maybe made read-only, read back and
 * unmapped, while the other threads (and processes) do the same. */
static int thread_main(void *arg) {
    long t = (long)arg;
    uint64_t seed = rng ^ ((uint64_t)(t + 1) * 0x2545f4914f6cdd1dull);
    for (long i = 0; i < rounds; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        long whole = sys_mmap(0, OBJ_PAGES * PG, RW, SH, 3, 0);
        if (whole < 0) return 1;
        __atomic_fetch_add(&((volatile uint64_t *)(uintptr_t)whole)[worker_id * THREADS + t], 1, __ATOMIC_RELAXED);
        uint64_t off = 1 + seed % 4, pages = OBJ_PAGES - off;
        long va = sys_mmap(0, pages * PG, RW, SH, 3, off * PG);
        if (va < 0) return 2;
        volatile uint64_t *v = (volatile uint64_t *)(uintptr_t)va;
        uint64_t pg = seed % pages, slot = pg * 512 + 64 * (uint64_t)worker_id + (uint64_t)t;
        v[slot] = seed;
        if (seed & 2) sys_mprotect((uint64_t)va + pg * PG, PG, R);
        if (v[slot] != seed) return 3;
        /* the same word through the whole view */
        if (((volatile uint64_t *)(uintptr_t)whole)[(off + pg) * 512 + 64 * (uint64_t)worker_id + (uint64_t)t] != seed) return 4;
        if (sys_munmap((uint64_t)va, pages * PG) || sys_munmap((uint64_t)whole, OBJ_PAGES * PG)) return 5;
    }
    return 0;
}

static int worker(int argc, char **argv) {
    if (argc < 4) return 9;
    worker_id = (int)arg_num(2, argv + 1);
    rounds = arg_num(2, argv + 2);
    rng ^= (uint64_t)sys_getpid() * 0x9e3779b97f4a7c15ull;
    long tid[THREADS];
    for (long t = 0; t < THREADS; t++) {
        tid[t] = thread_start(thread_main, (void *)t, stacks[t], STK, 0, 0, 0);
        if (tid[t] < 0) return 8;
    }
    int bad = 0;
    for (long t = 0; t < THREADS; t++) {
        uint32_t v = 99;
        if (sys_thread_join(tid[t], &v, 0) != tid[t] || v) bad = 10 + (int)v;
    }
    return bad;
}

static void stress(void) {
    struct c2o_vmstats s0 = stats(0);
    long fd = sys_shm_create(OBJ_PAGES * PG, 0);
    if (fd < 3) fail(N, "create", fd);
    volatile uint64_t *a = map(fd, OBJ_PAGES, R, 0);
    static const char *const ids[WORKERS] = { "0", "1", "2", "3", "4" };
    long pid[WORKERS];
    for (int w = 0; w < WORKERS; w++) {
        char args[64];
        const char *argv[] = { "shmtest", "worker", ids[w], w == WORKERS - 1 ? "1000000" : "150", 0 };
        long len = pack_args(argv, args, sizeof args);
        pid[w] = child(args, (size_t)len, fd);
    }
    sys_close(fd);   /* the children and our mapping hold it now */
    sys_sleep_ms(30 + (long)(rnd() % 40));
    if (sys_kill(pid[WORKERS - 1], C2O_SIGKILL)) fail(N, "kill", 0);
    for (int w = 0; w < WORKERS; w++) {
        int st = wait_for(pid[w]);
        int want = w == WORKERS - 1 ? C2O_STATUS_SIGNAL(C2O_SIGKILL) : 0;
        if (st != want) fail(N, "a worker", st);
    }
    for (int w = 0; w < WORKERS - 1; w++)
        for (int t = 0; t < THREADS; t++)
            if (a[w * THREADS + t] != 150) fail(N, "a count", (long)a[w * THREADS + t]);
    sys_munmap((uint64_t)(uintptr_t)a, OBJ_PAGES * PG);
    struct c2o_vmstats s1 = stats(0);
    if (s1.all_objects != s0.all_objects || s1.owned_objects != s0.owned_objects) fail(N, "objects left", (long)s1.all_objects);
    print("c2o: user: shmtest: stress ok\n");
}

int main(int argc, char **argv) {
    if (argc > 1 && is(argv[1], "see")) return see();
    if (argc > 1 && is(argv[1], "ro-fd")) return ro_fd();
    if (argc > 1 && is(argv[1], "ro-map")) return ro_map();
    if (argc > 1 && is(argv[1], "keep")) return keep();
    if (argc > 1 && is(argv[1], "exec")) return exec_child();
    if (argc > 1 && is(argv[1], "after-exec")) return after_exec();
    if (argc > 1 && is(argv[1], "limit")) return limit();
    if (argc > 1 && is(argv[1], "worker")) return worker(argc, argv);
    if (argc > 1 && is(argv[1], "stress")) {
        stress();
        return 0;
    }
    refusals();
    basics();
    edges();
    between();
    int st = wait_for(child("shmtest\0limit", 14, -1));
    if (st) fail(N, "limit child", st);
    print("c2o: user: shmtest: racing creates stop at the per-process limit\n");
    return 0;
}
