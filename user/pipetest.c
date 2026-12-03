/* K9: pipes, dup2 and children's descriptors. Our own code.
 *   pipetest       every check below
 *   pipetest cat   copy fd 0 to fd 1 until the end (the child of the fd-map test) */
#include "c2o.h"

#define N "pipetest"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define STK (64 * 1024)

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static long write_all(long fd, const uint8_t *p, long n) {
    long done = 0;
    while (done < n) {
        long r = sys_write(fd, p + done, (size_t)(n - done));
        if (r <= 0) return r;
        done += r;
    }
    return done;
}

static int cat(void) {
    static uint8_t buf[4096];
    for (;;) {
        long r = sys_read(0, buf, sizeof buf);
        if (r == 0) return 0;
        if (r < 0 || write_all(1, buf, r) != r) return 3;
    }
}

static void basics(void) {
    int32_t fds[2] = { -1, -1 };
    char buf[64];
    long r;
    if (sys_pipe(fds) || fds[0] < 3 || fds[1] < 3 || fds[0] == fds[1]) fail(N, "pipe", fds[0]);
    if ((r = sys_write(fds[1], "hello", 5)) != 5) fail(N, "write", r);
    struct c2o_stat st;
    if (sys_fstat(fds[0], &st) || st.type != C2O_T_PIPE || st.size != 5) fail(N, "fstat", (long)st.size);
    if (st.ino >= 0xffff000000000000ull) fail(N, "a kernel address as the inode number", 0);
    if (sys_seek(fds[0], 0, C2O_SEEK_SET) != C2O_EINVAL) fail(N, "seek a pipe", 0);
    if (sys_read(fds[1], buf, 1) != C2O_EBADF || sys_write(fds[0], "x", 1) != C2O_EBADF) fail(N, "wrong ends", 0);
    if ((r = sys_read(fds[0], buf, sizeof buf)) != 5 || memcmp(buf, "hello", 5)) fail(N, "read", r);
    /* dup2: the write end lives on in fd 9 */
    if ((r = sys_dup2(fds[1], 9)) != 9) fail(N, "dup2", r);
    if (sys_close(fds[1])) fail(N, "close", 0);
    if ((r = sys_write(9, "ab", 2)) != 2) fail(N, "write through the copy", r);
    if ((r = sys_read(fds[0], buf, sizeof buf)) != 2) fail(N, "read from the copy", r);
    if ((r = sys_dup2(9, -1)) < 0) fail(N, "dup2 lowest", r);
    sys_close(r);
    if (sys_dup2(31, 4) != C2O_EBADF || sys_dup2(9, C2O_FD_MAX) != C2O_EBADF || sys_dup2(9, -2) != C2O_EBADF)
        fail(N, "dup2 errors", 0);
    if (sys_dup2(9, 9) != 9) fail(N, "dup2 onto itself", 0);
    sys_close(9);
    if ((r = sys_read(fds[0], buf, sizeof buf)) != 0) fail(N, "end of data with no writer", r);
    sys_close(fds[0]);
    /* no reader: EPIPE (SIGPIPE ignored here) */
    struct c2o_sigaction ign = { C2O_SIG_IGN, 0, 0, 0 };
    sys_sigaction(C2O_SIGPIPE, &ign, 0);
    sys_pipe(fds);
    sys_close(fds[0]);
    if ((r = sys_write(fds[1], "x", 1)) != C2O_EPIPE) fail(N, "EPIPE", r);
    sys_close(fds[1]);
    if (sys_pipe((int32_t *)8) != C2O_EFAULT) fail(N, "pipe into 8", 0);
    /* a pipe holds 64 KiB */
    sys_pipe(fds);
    static uint8_t big[C2O_PIPE_SIZE + 100];
    long t0 = sys_clock_ms();
    (void)t0;
    if ((r = sys_write(fds[1], big, C2O_PIPE_SIZE)) != C2O_PIPE_SIZE) fail(N, "fill", r);
    if (sys_fstat(fds[1], &st) || st.size != C2O_PIPE_SIZE) fail(N, "full", (long)st.size);
    for (long got = 0; got < C2O_PIPE_SIZE; got += r)
        if ((r = sys_read(fds[0], big, sizeof big)) <= 0 || r > 4096) fail(N, "drain in pieces of at most 4 KiB", r);
    if (sys_fstat(fds[0], &st) || st.size != 0) fail(N, "drained", (long)st.size);
    sys_close(fds[0]);
    sys_close(fds[1]);
    print("c2o: user: pipetest: read, write, end of data, EPIPE, dup2 ok\n");
}

/* ---- many writers: writes up to 4 KiB never mix ---- */
enum { WRITERS = 4, RECS = 500, REC = 100 };
static int32_t shared[2];
static int writer(void *arg) {
    uint8_t rec[REC];
    memset(rec, 'A' + (int)(long)arg, sizeof rec);
    for (int i = 0; i < RECS; i++)
        if (sys_write(shared[1], rec, REC) != REC) return 1;
    return 0;
}

static void atomic(uint8_t *st) {
    if (sys_pipe(shared)) fail(N, "pipe", 0);
    long tid[WRITERS];
    for (long i = 0; i < WRITERS; i++) tid[i] = thread_start(writer, (void *)i, st + i * STK, STK, 0, 0, 0);
    static uint8_t got[REC];
    long seen[WRITERS] = { 0 };
    for (long n = 0; n < WRITERS * RECS; n++) {
        long have = 0;
        while (have < REC) {
            long r = sys_read(shared[0], got + have, (size_t)(REC - have));
            if (r <= 0) fail(N, "atomic read", r);
            have += r;
        }
        for (int k = 1; k < REC; k++) if (got[k] != got[0]) fail(N, "writes mixed", n);
        if (got[0] < 'A' || got[0] >= 'A' + WRITERS) fail(N, "record", got[0]);
        seen[got[0] - 'A']++;
    }
    for (long i = 0; i < WRITERS; i++) {
        uint32_t v = 9;
        if (sys_thread_join(tid[i], &v, 0) != tid[i] || v || seen[i] != RECS) fail(N, "writer", i);
    }
    sys_close(shared[0]);
    sys_close(shared[1]);
    print("c2o: user: pipetest: 4 writers, records never mixed\n");
}

/* ---- a child's fd 0 and 1 are pipes (spawnx fd map) ---- */
enum { MOVE = 1 << 20 };
static int32_t to_child[2], from_child[2];
static int feed(void *arg) {
    (void)arg;
    static uint8_t chunk[8192];
    for (long off = 0; off < MOVE; off += sizeof chunk) {
        for (unsigned i = 0; i < sizeof chunk; i++) chunk[i] = (uint8_t)((off + i) * 7 + 3);
        if (write_all(to_child[1], chunk, sizeof chunk) != (long)sizeof chunk) return 1;
    }
    sys_close(to_child[1]);   /* end of data for the child */
    return 0;
}

static void child_pipes(uint8_t *st) {
    if (sys_pipe(to_child) || sys_pipe(from_child)) fail(N, "pipes", 0);
    static const char path[] = "/bin/pipetest", args[] = "pipetest\0cat";
    int32_t map[3] = { to_child[0], from_child[1], 2 };
    struct c2o_spawnx_fds rq;
    memset(&rq, 0, sizeof rq);
    rq.x.path = (uint64_t)(uintptr_t)path;
    rq.x.path_len = sizeof path - 1;
    rq.x.args = (uint64_t)(uintptr_t)args;
    rq.x.args_len = sizeof args;
    rq.x.flags = C2O_SPAWNX_FDMAP;
    rq.map = (uint64_t)(uintptr_t)map;
    rq.map_len = 3;
    long pid = sys_spawnx(&rq.x);
    if (pid <= 0) fail(N, "spawnx with a map", pid);
    /* our copies of the child's ends go, so the ends' last holders are the child and the feeder */
    sys_close(to_child[0]);
    sys_close(from_child[1]);
    long t = thread_start(feed, 0, st, STK, 0, 0, 0);
    static uint8_t buf[4096];
    long total = 0;
    for (;;) {
        long r = sys_read(from_child[0], buf, sizeof buf);
        if (r < 0) fail(N, "read from the child", r);
        if (!r) break;
        for (long i = 0; i < r; i++)
            if (buf[i] != (uint8_t)((total + i) * 7 + 3)) fail(N, "bytes through the child", total + i);
        total += r;
    }
    if (total != MOVE) fail(N, "bytes moved", total);
    int status;
    uint32_t v;
    if (sys_wait(pid, &status, 0) != pid || status) fail(N, "child", status);
    if (sys_thread_join(t, &v, 0) != t || v) fail(N, "feeder", (long)v);
    sys_close(from_child[0]);
    /* map errors: nothing starts */
    int32_t bad[2] = { 0, 29 };
    rq.map = (uint64_t)(uintptr_t)bad;
    rq.map_len = 2;
    if ((pid = sys_spawnx(&rq.x)) != C2O_EBADF) fail(N, "map with a closed fd", pid);
    rq.map_len = C2O_FD_MAX + 1;
    if ((pid = sys_spawnx(&rq.x)) != C2O_EINVAL) fail(N, "map too long", pid);
    rq.x.flags = 2;
    if ((pid = sys_spawnx(&rq.x)) != C2O_EINVAL) fail(N, "unknown spawnx flag", pid);
    rq.x.flags = C2O_SPAWNX_FDMAP;
    rq.map_len = 0;
    if (sys_execx(&rq.x) != C2O_EINVAL) fail(N, "execx with a map", 0);
    print("c2o: user: pipetest: 1 MiB through a child's fd 0 and 1\n");
}

int main(int argc, char **argv) {
    if (argc > 1 && is(argv[1], "cat")) return cat();
    long sr = sys_mmap(0, WRITERS * STK, RW, C2O_MAP_ANON, -1, 0);
    if (sr < 0) fail(N, "mmap", sr);
    basics();
    atomic((uint8_t *)sr);
    child_pipes((uint8_t *)sr);
    print("c2o: user: pipetest ok\n");
    return 0;
}
