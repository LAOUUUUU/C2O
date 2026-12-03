/* K10 from user space (decision 024): long names and 4 KiB paths, 256
 * fds, symbolic links, rename, owners/modes/times, ftruncate, statfs, a
 * case-insensitive mount (/k10ci) and a path overlay (/k10ov, set up by
 * the kernel test for native programs), nanosecond clocks, getentropy,
 * random placement. Modes: fs, time, random, place <file>. Our own code. */
#include "c2o.h"

#define N "k10test"
#define T(cond, what, got) do { if (!(cond)) fail(N, what, (long)(got)); } while (0)
#define L(s) (s), strlen(s)

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static long put(const char *p, const char *text) {
    long fd = sys_open(L(p), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC);
    if (fd < 0) return fd;
    long w = sys_write(fd, text, strlen(text));
    sys_close(fd);
    return w == (long)strlen(text) ? 0 : -100;
}

static char got[256];
static const char *get(const char *p) {
    long fd = sys_open(L(p), C2O_O_READ);
    if (fd < 0) return "(missing)";
    long n = sys_read(fd, got, sizeof got - 1);
    sys_close(fd);
    got[n < 0 ? 0 : n] = 0;
    return got;
}

static char deep[C2O_PATH_MAX + 64];

static void test_fs(void) {
    long r, fd;
    struct c2o_statx x;
    struct c2o_statfs fs;
    char buf[C2O_PATH_MAX];
    T((r = sys_mkdir(P("/tmp/k10"))) == 0, "mkdir", r);
    T((r = sys_chdir(P("/tmp/k10"))) == 0, "chdir", r);

    /* a 255-byte name, listed whole */
    char name[C2O_NAME_MAX + 2];
    memset(name, 'n', C2O_NAME_MAX);
    name[C2O_NAME_MAX] = 0;
    T((r = put(name, "long")) == 0, "255-byte name", r);
    fd = sys_open(P("."), C2O_O_READ);
    struct c2o_dirent e;
    T(sys_readdir(fd, &e) == 1 && e.name_len == C2O_NAME_MAX && is(e.name, name), "readdir long name", e.name_len);
    sys_close(fd);
    T((r = sys_unlink(L(name))) == 0, "unlink long", r);
    name[C2O_NAME_MAX] = 'n';
    T((r = sys_open(name, C2O_NAME_MAX + 1, C2O_O_WRITE | C2O_O_CREATE)) == C2O_ENAMETOOLONG, "256-byte name", r);

    /* a path of 4,000 bytes, 16 directories deep */
    size_t n = 0;
    memcpy(deep, "/tmp/k10", 8);
    n = 8;
    for (int i = 0; i < 16; i++) {
        deep[n++] = '/';
        memset(deep + n, 'a' + i, 240);
        n += 240;
        deep[n] = 0;
        T((r = sys_mkdir(deep, n)) == 0, "deep mkdir", r);
    }
    memcpy(deep + n, "/f", 3);
    T((r = put(deep, "deep")) == 0, "deep file", r);
    T(is(get(deep), "deep"), "deep read", 0);
    deep[n] = 0;
    T((r = sys_chdir(deep, n)) == 0, "deep chdir", r);
    T((r = sys_getcwd(buf, sizeof buf)) == (long)n && is(buf, deep), "deep getcwd", r);
    T(is(get("f"), "deep"), "deep relative read", 0);
    T((r = sys_chdir(P("/tmp/k10"))) == 0, "chdir back", r);
    deep[n] = '/';                                   /* one more 240-byte name: 4,105 bytes */
    memset(deep + n + 1, 'z', 240);
    T(n + 241 > C2O_PATH_MAX - 1, "the test path is long enough", n);
    T((r = sys_mkdir(deep, n + 241)) == C2O_ENAMETOOLONG, "over 4 KiB", r);

    /* 256 descriptors */
    long first = -1, last = -1, count = 0;
    for (;;) {
        long d = sys_open(P("/tmp/k10"), C2O_O_READ);
        if (d < 0) { T(d == C2O_EMFILE, "EMFILE", d); break; }
        if (first < 0) first = d;
        last = d;
        count++;
    }
    T(first == 3 && last == C2O_FD_MAX - 1 && count == C2O_FD_MAX - 3, "256 fds", last);
    for (long d = first; d <= last; d++) sys_close(d);

    /* links */
    T((r = put("t.txt", "target")) == 0, "target", r);
    T((r = sys_symlink(P("t.txt"), P("l"))) == 0, "symlink", r);
    T((r = sys_symlink(P("/tmp/k10"), P("dl"))) == 0, "dir symlink", r);
    T(is(get("l"), "target") && is(get("dl/l"), "target"), "follow", 0);
    T((r = sys_readlink(P("l"), buf, sizeof buf)) == 5 && !memcmp(buf, "t.txt", 5), "readlink", r);
    T((r = sys_readlink(P("l"), buf, 2)) == 5, "readlink short buffer", r);
    T((r = sys_readlink(P("t.txt"), buf, sizeof buf)) == C2O_EINVAL, "readlink a file", r);
    T((r = sys_statx(P("l"), C2O_AT_NOFOLLOW, &x)) == 0 && x.type == C2O_T_LINK && x.size == 5, "lstat", x.type);
    T((r = sys_statx(P("l"), 0, &x)) == 0 && x.type == C2O_T_FILE && x.size == 6, "stat through", x.type);
    T((r = sys_open(P("l"), C2O_O_READ | C2O_O_NOFOLLOW)) == C2O_ELOOP, "nofollow", r);
    T((r = sys_symlink(P("loop"), P("loop"))) == 0 && (r = sys_open(P("loop"), C2O_O_READ)) == C2O_ELOOP, "loop", r);
    T((r = sys_symlink("", 0, P("e"))) == C2O_ENOENT, "empty target", r);
    T((r = sys_chdir(P("dl"))) == 0 && sys_getcwd(buf, sizeof buf) == 8 && is(buf, "/tmp/k10"), "chdir through", r);

    /* rename */
    T((r = sys_rename(P("t.txt"), P("u.txt"), 0)) == 0 && is(get("u.txt"), "target"), "rename", r);
    T(is(get("l"), "(missing)"), "dangling now", 0);
    T((r = put("v.txt", "v")) == 0, "v", r);
    T((r = sys_rename(P("u.txt"), P("v.txt"), C2O_RENAME_NOREPLACE)) == C2O_EEXIST, "noreplace", r);
    T((r = sys_rename(P("u.txt"), P("v.txt"), 0)) == 0 && is(get("v.txt"), "target"), "replace", r);
    T((r = sys_rename(P("v.txt"), P("/dev/v"), 0)) == C2O_EXDEV || r == C2O_EROFS, "across mounts", r);
    T((r = sys_rename(P("/tmp/k10"), P("/tmp/k10/in"), 0)) == C2O_EINVAL, "under itself", r);

    /* modes, owners, times */
    fd = sys_open_mode(P("m.txt"), C2O_O_WRITE | C2O_O_CREATE, 0600);
    T(fd >= 0, "open with a mode", fd);
    T((r = sys_fstatx(fd, &x)) == 0 && x.mode == 0600 && x.nlink == 1 && x.dev >= 1, "mode kept", x.mode);
    int64_t born = x.btime_ns, now = sys_clock_ns(C2O_CLOCK_REALTIME);
    T(born > 1700000000ll * 1000000000ll && born <= now, "birth time is the wall clock", born / 1000000000);
    sys_sleep_ms(20);
    T((r = sys_write(fd, "1234", 4)) == 4, "write", r);
    T((r = sys_fstatx(fd, &x)) == 0 && x.mtime_ns > born && x.btime_ns == born, "modify time moves", x.mtime_ns - born);
    struct c2o_setattr a = { C2O_SET_MODE | C2O_SET_UID | C2O_SET_FLAGS | C2O_SET_MTIME, 0640, 501, 0,
                             C2O_ATTR_HIDDEN, 0, 0, 1234567890123456789ll, 0 };
    T((r = sys_fsetattr(fd, &a)) == 0, "fsetattr", r);
    T((r = sys_statx(P("m.txt"), 0, &x)) == 0 && x.mode == 0640 && x.uid == 501 && x.flags == C2O_ATTR_HIDDEN &&
          x.mtime_ns == 1234567890123456789ll, "setattr kept", x.mode);
    a.mask = 0x1000;
    T((r = sys_setattr(P("m.txt"), 0, &a)) == C2O_EINVAL, "bad mask", r);
    T((r = sys_ftruncate(fd, 100000)) == 0 && sys_fstatx(fd, &x) == 0 && x.size == 100000, "ftruncate up", x.size);
    T((r = sys_ftruncate(fd, 2)) == 0 && is(get("m.txt"), "12"), "ftruncate down", r);
    sys_close(fd);
    T((r = sys_open_mode(P("m2"), C2O_O_WRITE | C2O_O_CREATE, 010000)) == C2O_EINVAL, "bad mode", r);
    /* a big sparse file: past 64 MiB */
    fd = sys_open(P("big"), C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE);
    T(sys_seek(fd, (1l << 30) * 3, C2O_SEEK_SET) == (1l << 30) * 3 && sys_write(fd, "end", 3) == 3, "3 GiB offset", 0);
    T(sys_fstatx(fd, &x) == 0 && x.size == (1ull << 30) * 3 + 3 && x.alloc == 4096, "sparse", x.alloc);
    sys_close(fd);
    /* free space */
    T((r = sys_statfs(P("/tmp"), &fs)) == 0 && fs.kind == C2O_FSK_RAM && fs.name_max == 255 && fs.flags == 0 &&
          fs.free_bytes <= fs.total_bytes && fs.total_bytes > 100000000, "statfs", r);

    /* the case-insensitive mount */
    T((r = sys_statfs(P("/k10ci"), &fs)) == 0 && fs.flags == C2O_FS_FOLD, "statfs fold", fs.flags);
    T((r = put("/k10ci/Hello.TXT", "hi")) == 0, "ci create", r);
    T(is(get("/k10ci/HELLO.txt"), "hi"), "ci lookup", 0);
    T((r = sys_open(P("/k10ci/hello.txt"), C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL)) == C2O_EEXIST, "ci excl", r);
    fd = sys_open(P("/k10ci"), C2O_O_READ);
    T(sys_readdir(fd, &e) == 1 && is(e.name, "Hello.TXT"), "ci keeps the case", 0);
    sys_close(fd);
    T((r = sys_rename(P("/k10ci/hello.txt"), P("/k10ci/HELLO.TXT"), 0)) == 0, "ci case rename", r);
    fd = sys_open(P("/k10ci"), C2O_O_READ);
    T(sys_readdir(fd, &e) == 1 && is(e.name, "HELLO.TXT"), "ci new case", 0);
    sys_close(fd);
    T((r = put("/k10ci/bad\xff", "x")) == C2O_EILSEQ, "ci not WTF-8", r);
    T((r = put("/k10ci/\xc3\xa9t\xc3\xa9", "summer")) == 0 && is(get("/k10ci/\xc3\x89T\xc3\x89"), "summer"), "ci é", r);
    T(sys_unlink(P("/k10ci/hello.txt")) == 0 && sys_unlink(P("/k10ci/\xc3\x89t\xc3\xa9")) == 0, "ci unlink", 0);

    /* the overlay: /k10ov is /k10pack first, then the real /k10ov */
    T(is(get("/k10ov/pack.txt"), "from the pack"), "overlay file", 0);
    T(is(get("/k10ov/both.txt"), "pack wins"), "overlay wins", 0);
    T(is(get("/k10ov/real.txt"), "real"), "real file through", 0);
    T((r = sys_open(P("/k10ov/pack.txt"), C2O_O_WRITE)) == C2O_EROFS, "overlay read-only", r);
    T((r = sys_unlink(P("/k10ov/pack.txt"))) == C2O_EROFS, "overlay unlink", r);
    T((r = put("/k10ov/new.txt", "new")) == 0 && is(get("/k10pack/new.txt"), "(missing)"), "new names go to the real tree", r);
    T((r = sys_unlink(P("/k10ov/new.txt"))) == 0, "unlink a real one", r);
    fd = sys_open(P("/k10ov"), C2O_O_READ);
    int seen = 0;
    while (sys_readdir(fd, &e) == 1) seen++;
    sys_close(fd);
    T(seen == 3, "merged listing", seen);                         /* pack.txt both.txt real.txt */
    T((r = sys_statfs(P("/k10ov/pack.txt"), &fs)) == 0 && (fs.flags & C2O_FS_RDONLY), "overlay statfs", fs.flags);

    /* bad pointers */
    T((r = sys_statx(P("l"), 0, (struct c2o_statx *)8)) == C2O_EFAULT, "statx EFAULT", r);
    T((r = sys_fstatx(0, (struct c2o_statx *)8)) == C2O_EFAULT, "fstatx EFAULT", r);
    T((r = sys_setattr(P("m.txt"), 0, (struct c2o_setattr *)8)) == C2O_EFAULT, "setattr EFAULT", r);
    T((r = sys_statfs(P("/"), (struct c2o_statfs *)8)) == C2O_EFAULT, "statfs EFAULT", r);
    T((r = sys_rename((char *)8, 3, P("x"), 0)) == C2O_EFAULT, "rename EFAULT", r);
    T((r = sys_readlink(P("dl"), (char *)8, 10)) == C2O_EFAULT, "readlink EFAULT", r);
    T((r = sys_statx(P("l"), 7, &x)) == C2O_EINVAL, "statx flags", r);
    T((r = sys_ftruncate(99, 0)) == C2O_EBADF, "ftruncate EBADF", r);

    /* clean up */
    sys_chdir(P("/"));
    static const char *const files[] = { "/tmp/k10/l", "/tmp/k10/dl", "/tmp/k10/loop", "/tmp/k10/v.txt",
                                         "/tmp/k10/m.txt", "/tmp/k10/big" };
    for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++)
        T((r = sys_unlink(L(files[i]))) == 0, files[i], r);
    for (int i = 16; i > 0; i--) {
        size_t l = 8 + (size_t)i * 241;
        deep[l] = 0;
        if (i == 16) {
            memcpy(deep + l, "/f", 3);
            T(sys_unlink(deep, l + 2) == 0, "deep unlink", 0);
            deep[l] = 0;
        }
        T((r = sys_unlink(deep, l)) == 0, "deep rmdir", r);
    }
    T((r = sys_unlink(P("/tmp/k10"))) == 0, "rmdir", r);
    print("c2o: user: k10test: names, paths, 256 fds, links, rename, metadata, statfs ok\n");
    print("c2o: user: k10test: case-insensitive mount and overlay ok\n");
}

static void test_time(void) {
    long m0 = sys_clock_ns(C2O_CLOCK_MONOTONIC), r0 = sys_clock_ns(C2O_CLOCK_REALTIME);
    T(m0 > 0, "monotonic", m0);
    T(r0 > 1735689600l * 1000000000l, "realtime after 2025", r0 / 1000000000);
    T(sys_clock_ns(2) == C2O_EINVAL, "bad clock", 0);
    long ms0 = sys_clock_ms();
    sys_sleep_ms(100);
    long m1 = sys_clock_ns(C2O_CLOCK_MONOTONIC), r1 = sys_clock_ns(C2O_CLOCK_REALTIME), ms1 = sys_clock_ms();
    T(m1 - m0 >= 100000000 && m1 - m0 < 2000000000, "monotonic step", m1 - m0);
    T(r1 - r0 >= 100000000 && r1 - r0 < 2000000000, "realtime step", r1 - r0);
    long d = (m1 / 1000000 - ms1);
    T(d >= -2 && d <= 2 && ms1 >= ms0, "ns and ms agree", d);
    long prev = sys_clock_ns(C2O_CLOCK_MONOTONIC);
    for (int i = 0; i < 1000; i++) {
        long now = sys_clock_ns(C2O_CLOCK_MONOTONIC);
        T(now >= prev, "monotonic never goes back", now - prev);
        prev = now;
    }
    print("c2o: user: k10test: clocks ok (realtime ");
    print_num(r1 / 1000000000);
    print(" s since 1970)\n");
}

static void test_random(void) {
    static uint8_t a[256], b[256];
    long r;
    T((r = sys_getentropy(a, 256, 0)) == 0, "getentropy 256", r);
    T((r = sys_getentropy(b, 256, C2O_GRND_NONBLOCK)) == 0, "getentropy nonblock", r);
    T(memcmp(a, b, 256) != 0, "two answers differ", 0);
    T((r = sys_getentropy(a, 257, 0)) == C2O_EINVAL, "too long", r);
    T((r = sys_getentropy(a, 0, 0)) == 0, "empty", r);
    T((r = sys_getentropy((void *)8, 16, 0)) == C2O_EFAULT, "EFAULT", r);
    T((r = sys_getentropy(a, 16, 2)) == C2O_EINVAL, "flags", r);
    /* every byte value about as often: 64 KiB in 256-byte calls */
    static unsigned hist[256];
    for (int k = 0; k < 256; k++) {
        T(sys_getentropy(a, 256, 0) == 0, "loop", k);
        for (int i = 0; i < 256; i++) hist[a[i]]++;
    }
    unsigned lo = ~0u, hi = 0;
    for (int i = 0; i < 256; i++) { if (hist[i] < lo) lo = hist[i]; if (hist[i] > hi) hi = hist[i]; }
    T(lo > 160 && hi < 360, "uniform", hi);                      /* 256 expected, about 6 sd */
    print("c2o: user: k10test: getentropy ok\n");
}

/* Write where an unhinted mmap landed into file (the kernel test compares
 * several runs). */
static void place(const char *file) {
    long a = sys_mmap(0, 65536, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON, -1, 0);
    T(a > 0, "mmap", a);
    long fd = sys_open(L(file), C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC);
    T(fd >= 0 && sys_write(fd, &a, sizeof a) == sizeof a, "write place", fd);
    sys_close(fd);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "fs";
    if (is(mode, "fs")) test_fs();
    else if (is(mode, "time")) test_time();
    else if (is(mode, "random")) test_random();
    else if (is(mode, "place") && argc > 2) place(argv[2]);
    else if (is(mode, "nonblock")) {
        uint8_t x[8];
        long r = sys_getentropy(x, 8, C2O_GRND_NONBLOCK);
        T(r == C2O_EAGAIN, "unseeded: EAGAIN", r);
        r = sys_getentropy((void *)8, 8, C2O_GRND_NONBLOCK);       /* a bad buffer is refused first */
        T(r == C2O_EFAULT, "unseeded: EFAULT before EAGAIN", r);
        print("c2o: user: k10test: unseeded getentropy says EAGAIN\n");
    } else fail(N, "mode", 0);
    return 0;
}
