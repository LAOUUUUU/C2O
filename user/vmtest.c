/* K8 part b: the native memory calls. Our own code.
 *   vmtest              every check below; children for the faults
 *   vmtest big          maps 1 GiB and touches 1,024 pages of it (more than RAM if eager)
 *   vmtest kill-unmap   touches a page it unmapped          (must be killed)
 *   vmtest kill-ro      writes a page it made read-only     (must be killed)
 *   vmtest kill-reserve touches a reservation               (must be killed)
 *   vmtest kill-none    touches a page with no access       (must be killed)
 *   vmtest kill-exec    runs code in a read-write page      (must be killed)
 *   vmtest kill-write   writes a read-only file mapping     (must be killed) */
#include "c2o.h"

#define N "vmtest"
#define RW (C2O_PROT_READ | C2O_PROT_WRITE)
#define RX (C2O_PROT_READ | C2O_PROT_EXEC)
#define KIB 1024ull
#define MIB (1024 * KIB)

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static uint64_t map(uint64_t addr, uint64_t len, long prot, long flags) {
    long r = sys_mmap(addr, len, prot, flags | C2O_MAP_ANON, -1, 0);
    if (r < 0) fail(N, "mmap", r);
    return (uint64_t)r;
}

typedef int (*fn_t)(void);
/* mov w0, #v; ret */
static void put_code(uint64_t at, int v) {
    volatile uint32_t *c = (volatile uint32_t *)at;
    c[0] = 0x52800000u | ((uint32_t)v << 5);
    c[1] = 0xd65f03c0u;
}

static void anon(void) {
    uint64_t a = map(0, MIB, RW, 0);
    if (a % (64 * KIB) || a >= (1ull << 47) || a < USER_MIN) fail(N, "kernel-picked address", (long)a);
    for (uint64_t off = 0; off < MIB; off += 4096) if (*(volatile uint64_t *)(a + off)) fail(N, "demand-zero", (long)off);
    for (uint64_t off = 0; off < MIB; off += 4096) *(volatile uint64_t *)(a + off) = off ^ 0x5a5a;
    for (uint64_t off = 0; off < MIB; off += 4096)
        if (*(volatile uint64_t *)(a + off) != (off ^ 0x5a5a)) fail(N, "kept", (long)off);
    /* A hole in the middle; the rest stays. */
    if (sys_munmap(a + 64 * KIB, 64 * KIB)) fail(N, "munmap", 0);
    if (*(volatile uint64_t *)(a + 128 * KIB) != ((128 * KIB) ^ 0x5a5a)) fail(N, "after the hole", 0);
    if (sys_munmap(a + 64 * KIB, 64 * KIB)) fail(N, "munmap a hole again", 0);
    if (sys_munmap(a + 1, 4096) != C2O_EINVAL || sys_munmap(a, 0) != C2O_EINVAL) fail(N, "munmap args", 0);
    /* NOREPLACE and FIXED. */
    if (sys_mmap(a, 4096, RW, C2O_MAP_ANON | C2O_MAP_NOREPLACE, -1, 0) != C2O_EEXIST) fail(N, "noreplace", 0);
    if (map(a, 8192, RW, C2O_MAP_FIXED) != a) fail(N, "fixed", 0);
    if (*(volatile uint64_t *)a || *(volatile uint64_t *)(a + 4096)) fail(N, "fixed replaced with zeros", 0);
    if (*(volatile uint64_t *)(a + 8192) != (8192 ^ 0x5a5a)) fail(N, "fixed left the rest", 0);
    /* A hint that is free is taken. */
    uint64_t h = a + 64 * KIB;
    if (map(h, 4096, RW, 0) != h) fail(N, "hint", 0);
    /* Small maps the kernel places are 64 KiB apart too. */
    uint64_t s1 = map(0, 4096, RW, 0), s2 = map(0, 4096, RW, 0);
    if (s1 % (64 * KIB) || s2 % (64 * KIB) || s1 == s2) fail(N, "64 KiB steps", (long)s2);
    /* Argument checks. */
    if (sys_mmap(0, 4096, RW | C2O_PROT_EXEC, C2O_MAP_ANON, -1, 0) != C2O_EINVAL) fail(N, "W+X mmap", 0);
    if (sys_mmap(0, 0, RW, C2O_MAP_ANON, -1, 0) != C2O_EINVAL) fail(N, "empty", 0);
    if (sys_mmap(0, 4096, RW, C2O_MAP_ANON | 0x100, -1, 0) != C2O_EINVAL) fail(N, "unknown flag", 0);
    if (sys_mmap(0, 4096, 8, C2O_MAP_ANON, -1, 0) != C2O_EINVAL) fail(N, "unknown prot", 0);
    if (sys_mmap(0x1000, 4096, RW, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0) != C2O_EINVAL) fail(N, "under USER_MIN", 0);
    if (sys_mmap(a + 1, 4096, RW, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0) != C2O_EINVAL) fail(N, "unaligned fixed", 0);
    /* The guard under the stack can't be mapped over or removed. */
    uint64_t under = USER_STACK_TOP - 64 * KIB - 4096;
    if (sys_mmap(under, 4096, RW, C2O_MAP_ANON | C2O_MAP_NOREPLACE, -1, 0) != C2O_EEXIST) fail(N, "stack guard taken", 0);
    if (sys_mmap(under, 4096, RW, C2O_MAP_ANON | C2O_MAP_FIXED, -1, 0) != C2O_EINVAL) fail(N, "stack guard replaced", 0);
    if (sys_munmap(under, 4096) != C2O_EINVAL) fail(N, "stack guard unmapped", 0);
    /* 16 TiB, lazily: unmapping and protecting it walks only what is there. */
    long huge = sys_mmap(0, 16ull << 40, RW, C2O_MAP_ANON, -1, 0);
    if (huge < 0) fail(N, "16 TiB map", huge);
    *(volatile char *)(huge + (8ull << 40)) = 1;
    long t0 = sys_clock_ms();
    if (sys_mprotect(huge, 16ull << 40, C2O_PROT_READ) || sys_munmap(huge, 16ull << 40)) fail(N, "huge protect/unmap", 0);
    if (sys_mmap(0, 16ull << 40, RW, C2O_MAP_ANON | C2O_MAP_GUARD, -1, 0) < 0) fail(N, "huge guard map", 0);
    if (sys_clock_ms() - t0 > 2000) fail(N, "huge ranges were slow (ms)", sys_clock_ms() - t0);
    print("c2o: user: vmtest: anonymous memory, holes, fixed and hinted maps ok\n");
}

/* Write code, make it executable, run it; again with other code. Under
 * HVF this needs the I-cache sync on every RW -> RX change. */
static void code(void) {
    uint64_t c = map(0, 4096, RW, 0);
    for (int i = 0; i < 64; i++) {
        put_code(c, i);
        if (sys_mprotect(c, 4096, RX)) fail(N, "mprotect RX", i);
        if (((fn_t)c)() != i) fail(N, "new code ran", i);
        if (sys_mprotect(c, 4096, RW)) fail(N, "mprotect RW", i);
    }
    if (sys_mprotect(c, 4096, RW | C2O_PROT_EXEC) != C2O_EINVAL) fail(N, "W+X mprotect", 0);
    if (sys_mprotect(c + 1, 4096, RX) != C2O_EINVAL) fail(N, "unaligned mprotect", 0);
    uint64_t hole = map(0, 3 * 4096, RW, 0);
    sys_munmap(hole + 4096, 4096);
    if (sys_mprotect(hole, 3 * 4096, C2O_PROT_READ) != C2O_EINVAL) fail(N, "mprotect over a hole", 0);
    print("c2o: user: vmtest: RW <-> RX 64 times, never W+X\n");
}

static void reserve_commit(void) {
    uint64_t r = (uint64_t)sys_mmap(0, 256 * KIB, 0, C2O_MAP_RESERVE, -1, 0);
    if ((long)r < 0 || r % (64 * KIB)) fail(N, "reserve", (long)r);
    if (map(r + 64 * KIB, 64 * KIB, RW, C2O_MAP_FIXED) != r + 64 * KIB) fail(N, "commit", 0);
    *(volatile uint64_t *)(r + 64 * KIB) = 77;
    if (sys_mmap(r + 64 * KIB, 64 * KIB, 0, C2O_MAP_FIXED | C2O_MAP_RESERVE, -1, 0) != (long)(r + 64 * KIB))
        fail(N, "decommit", 0);
    map(r + 64 * KIB, 64 * KIB, RW, C2O_MAP_FIXED);
    if (*(volatile uint64_t *)(r + 64 * KIB)) fail(N, "decommit dropped the data", 0);
    /* Guard pages: the first touch of each clears it, the data stays. */
    uint64_t g = map(0, 4 * 4096, RW, C2O_MAP_GUARD);
    for (int i = 0; i < 4; i++) *(volatile uint64_t *)(g + 4096 * (uint64_t)i) = (uint64_t)i + 1;
    for (int i = 0; i < 4; i++)
        if (*(volatile uint64_t *)(g + 4096 * (uint64_t)i) != (uint64_t)i + 1) fail(N, "guard page data", i);
    /* No access, then back. */
    uint64_t n = map(0, 4096, RW, 0);
    *(volatile uint64_t *)n = 99;
    if (sys_mprotect(n, 4096, 0) || sys_mprotect(n, 4096, C2O_PROT_READ)) fail(N, "mprotect none and back", 0);
    if (*(volatile uint64_t *)n != 99) fail(N, "data kept through no-access", 0);
    print("c2o: user: vmtest: reserve, commit, decommit, guard pages, no access\n");
}

static void file(void) {
    static char buf[64 * 1024];
    long fd = sys_open(P("/bin/hello"), C2O_O_READ);
    if (fd < 0) fail(N, "open", fd);
    struct c2o_stat st;
    sys_fstat(fd, &st);
    long n = sys_read(fd, buf, sizeof buf);
    if (n <= 0 || (uint64_t)n != st.size) fail(N, "read hello", n);
    uint64_t len = (st.size + 4095) / 4096 * 4096 + 8192;
    long m = sys_mmap(0, len, C2O_PROT_READ, 0, fd, 0);
    if (m < 0) fail(N, "mmap a file", m);
    if (memcmp((void *)m, buf, (size_t)n)) fail(N, "file bytes", 0);
    for (uint64_t i = (uint64_t)n; i < len; i++) if (((volatile char *)m)[i]) fail(N, "zeros past the end", (long)i);
    if (sys_seek(fd, 0, C2O_SEEK_CUR) != n) fail(N, "mapping pages left the fd's offset alone", 0);
    /* Private and writable: the file doesn't change. */
    long w = sys_mmap(0, 4096, RW, 0, fd, 0);
    ((volatile char *)w)[1] = 'X';
    char again[4];
    sys_seek(fd, 0, C2O_SEEK_SET);
    if (sys_read(fd, again, 4) != 4 || again[1] != 'E') fail(N, "private writes", again[1]);
    /* An offset: page 1 of the file. */
    if (st.size > 4096) {
        long o = sys_mmap(0, 4096, C2O_PROT_READ, 0, fd, 4096);
        if (o < 0 || memcmp((void *)o, buf + 4096, 16)) fail(N, "file offset", o);
    }
    if (sys_mmap(0, 4096, C2O_PROT_READ, 0, fd, 100) != C2O_EINVAL) fail(N, "unaligned offset", 0);
    if (sys_mmap(0, 4096, C2O_PROT_READ, 0, 99, 0) != C2O_EBADF) fail(N, "bad fd", 0);
    long wo = sys_open(P("/tmp/vmtest.wo"), C2O_O_WRITE | C2O_O_CREATE);
    if (sys_mmap(0, 4096, C2O_PROT_READ, 0, wo, 0) != C2O_EBADF) fail(N, "a write-only fd", 0);
    sys_close(wo);
    sys_unlink(P("/tmp/vmtest.wo"));
    long d = sys_open(P("/bin"), C2O_O_READ);
    if (sys_mmap(0, 4096, C2O_PROT_READ, 0, d, 0) != C2O_EINVAL) fail(N, "a directory", 0);
    /* read() and write() through pages that aren't there yet. */
    uint64_t fresh = map(0, 64 * KIB, RW, 0);
    sys_seek(fd, 0, C2O_SEEK_SET);
    if (sys_read(fd, (void *)(fresh + 4096 - 2), 64) != 64 || memcmp((void *)(fresh + 4094), buf, 64))
        fail(N, "read into fresh pages", 0);
    uint64_t z = map(0, 4096, RW, 0);
    long t = sys_open(P("/tmp/vmtest.bin"), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC);
    if (t < 0 || sys_write(t, (void *)(z + 100), 64) != 64) fail(N, "write from a fresh page", t);
    /* An untouched file mapping handed to write() and read(): its pages
     * come in before the file system takes its lock. */
    long src = sys_mmap(0, 8192, C2O_PROT_READ, 0, fd, 0);
    if (sys_write(t, (void *)src, 4096) != 4096) fail(N, "write from an untouched file mapping", 0);
    long dst = sys_mmap(0, 8192, RW, 0, fd, 0);
    long t2 = sys_open(P("/tmp/vmtest.bin"), C2O_O_READ);
    if (sys_read(t2, (void *)(dst + 4000), 200) != 200 || memcmp((void *)(dst + 4000 + 64), (void *)src, 16))
        fail(N, "read into an untouched file mapping", 0);
    sys_close(t2);
    sys_close(t);
    sys_unlink(P("/tmp/vmtest.bin"));
    sys_close(fd);
    sys_close(d);
    print("c2o: user: vmtest: private file mappings, read() into fresh pages\n");
}

static long child(const char *mode) {
    const char *av[] = { "vmtest", mode, 0 };
    long pid = spawnv("/bin/vmtest", av);
    int st = 0;
    if (pid <= 0 || sys_wait(pid, &st, 0) != pid) fail(N, "spawn child", pid);
    return st;
}

int main(int argc, char **argv) {
    if (argc == 2) {
        const char *m = argv[1];
        if (is(m, "big")) {
            uint64_t a = map(0, 1024 * MIB, RW, 0);
            for (uint64_t off = 0; off < 1024 * MIB; off += MIB) *(volatile char *)(a + off) = 1;
            return 0;
        }
        uint64_t a = map(0, 2 * 4096, RW, 0);
        /* Touched first, so a TLB may hold the page: the unmap and the
         * protection change must drop it everywhere. */
        if (is(m, "kill-unmap")) { *(volatile char *)a = 1; sys_munmap(a, 4096); return *(volatile char *)a; }
        if (is(m, "kill-ro")) { *(volatile char *)a = 1; sys_mprotect(a, 4096, C2O_PROT_READ); *(volatile char *)a = 2; return 0; }
        if (is(m, "kill-reserve")) {
            long r = sys_mmap(0, 4096, RW, C2O_MAP_RESERVE, -1, 0);
            return *(volatile char *)r;
        }
        if (is(m, "kill-none")) { sys_mprotect(a, 4096, 0); return *(volatile char *)a; }
        if (is(m, "kill-exec")) { put_code(a, 1); return ((fn_t)a)(); }
        if (is(m, "kill-write")) {
            long fd = sys_open(P("/bin/hello"), C2O_O_READ);
            long f = sys_mmap(0, 4096, C2O_PROT_READ, 0, fd, 0);
            *(volatile char *)f = 1;
            return 0;
        }
        fail(N, "mode", 0);
    }
    anon();
    code();
    reserve_commit();
    file();
    static const char *const kills[] = { "kill-unmap", "kill-ro", "kill-reserve", "kill-none", "kill-exec", "kill-write" };
    for (int i = 0; i < 6; i++)
        if (child(kills[i]) != C2O_STATUS_FAULT) fail(N, kills[i], i);
    if (child("big") != 0) fail(N, "1 GiB mapped, 1,024 pages touched", 0);
    print("c2o: user: vmtest: bad accesses killed, 1 GiB mapped lazily\n");
    print("c2o: user: vmtest ok\n");
    return 0;
}
