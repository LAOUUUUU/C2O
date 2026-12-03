/* Disk lane D7 (decision 027): the host's folder at /host from a program.
 * Our own code. The boot case fills the folder first (hello.txt, big.bin:
 * 1 MiB where byte i is (i * 7 + (i >> 11)) & 0xff, many/ with f000-f299,
 * long/ with one 255-byte name, special/fifo: a FIFO)
 * and checks what this leaves in out/ on the Mac afterwards.
 *   hosttest       read what the Mac put there, then write, rename, link,
 *                  remove, change modes and sizes under /host/out
 *   hosttest ro    a read-only share: reads work, every change is EROFS */
#include "c2o.h"

#define N "hosttest"

static uint8_t buf[600 * 1024];

static uint8_t big_byte(uint64_t i) { return (uint8_t)((i * 7 + (i >> 11)) & 0xff); }
static uint8_t out_byte(uint64_t i) { return (uint8_t)((i * 13 + 5) & 0xff); }

static long read_all(long fd, uint8_t *p, uint64_t cap) {
    uint64_t done = 0;
    for (;;) {
        long r = sys_read(fd, p + done, cap - done);
        if (r < 0) return r;
        if (r == 0 || done + (uint64_t)r == cap) return (long)(done + (uint64_t)r);
        done += (uint64_t)r;
    }
}

static long file(const char *path, size_t len, long flags) {
    long fd = sys_open_mode(path, len, flags, 0644);
    if (fd < 0) fail(N, path, fd);
    return fd;
}

/* One write call moves at most C2O_IO_MAX (64 KiB): loop. */
static void put(const char *path, size_t len, const void *data, size_t n) {
    long fd = file(path, len, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC);
    size_t done = 0;
    while (done < n) {
        long r = sys_write(fd, (const uint8_t *)data + done, n - done);
        if (r <= 0) fail(N, "write", r);
        done += (size_t)r;
    }
    sys_close(fd);
}

static uint64_t size_of(const char *path, size_t len) {
    struct c2o_statx st;
    long r = sys_statx(path, len, 0, &st);
    if (r) fail(N, "statx", r);
    return st.size;
}

static void reads(void) {
    struct c2o_statx st;
    long r = sys_statx(P("/host"), 0, &st);
    if (r || st.type != C2O_T_DIR) fail(N, "statx /host", r);
    if ((r = sys_statx(P("/host/hello.txt"), 0, &st)) || st.type != C2O_T_FILE || st.size != 19)
        fail(N, "statx hello.txt", r ? r : (long)st.size);
    if (!st.mtime_ns || !st.ino) fail(N, "times and inode numbers", 0);
    long fd = file(P("/host/hello.txt"), C2O_O_READ);
    if ((r = read_all(fd, buf, sizeof buf)) != 19 || memcmp(buf, "hello from the Mac\n", 19)) fail(N, "hello.txt", r);
    sys_close(fd);

    fd = file(P("/host/big.bin"), C2O_O_READ);
    if ((r = read_all(fd, buf, sizeof buf)) != (long)sizeof buf) fail(N, "big.bin, first part", r);
    for (uint64_t i = 0; i < sizeof buf; i++)
        if (buf[i] != big_byte(i)) fail(N, "big.bin byte", (long)i);
    if (sys_seek(fd, 0, C2O_SEEK_END) != 1 << 20) fail(N, "seek to the end", 0);
    if (sys_seek(fd, (1 << 20) - 100, C2O_SEEK_SET) < 0 || (r = read_all(fd, buf, 4096)) != 100) fail(N, "the tail", r);
    for (uint64_t i = 0; i < 100; i++)
        if (buf[i] != big_byte((1 << 20) - 100 + i)) fail(N, "tail byte", (long)i);
    sys_close(fd);

    /* 300 names, each once, in however many Treaddir batches it takes. */
    static uint8_t seen[300];
    memset(seen, 0, sizeof seen);
    fd = file(P("/host/many"), C2O_O_READ);
    struct c2o_dirent e;
    int n = 0;
    while ((r = sys_readdir(fd, &e)) == 1) {
        if (e.name_len != 4 || e.name[0] != 'f' || e.type != C2O_T_FILE) fail(N, "an entry in many/", e.name_len);
        int k = (e.name[1] - '0') * 100 + (e.name[2] - '0') * 10 + (e.name[3] - '0');
        if (k < 0 || k >= 300 || seen[k]++) fail(N, "a name twice or out of range", k);
        n++;
    }
    if (r != 0 || n != 300) fail(N, "many/ listed", n);
    sys_close(fd);

    /* Two open directories listed in turns (they share one node, so its
     * cursor jumps between them): each sees all 300 names, each once. */
    static uint8_t sa[300], sb[300];
    memset(sa, 0, sizeof sa);
    memset(sb, 0, sizeof sb);
    long a = file(P("/host/many"), C2O_O_READ), b = file(P("/host/many"), C2O_O_READ);
    int na = 0, nb = 0;
    for (int k = 0; k < 700; k++) {
        long fd2 = (k % 3) ? a : b;
        if (sys_readdir(fd2, &e) != 1) continue;
        int idx = (e.name[1] - '0') * 100 + (e.name[2] - '0') * 10 + (e.name[3] - '0');
        uint8_t *seen2 = fd2 == a ? sa : sb;
        if (idx < 0 || idx >= 300 || seen2[idx]++) fail(N, "a name twice in one listing", idx);
        if (fd2 == a) na++;
        else nb++;
    }
    while (sys_readdir(b, &e) == 1) {
        int idx = (e.name[1] - '0') * 100 + (e.name[2] - '0') * 10 + (e.name[3] - '0');
        if (idx < 0 || idx >= 300 || sb[idx]++) fail(N, "a name twice in one listing", idx);
        nb++;
    }
    if (na != 300 || nb != 300) fail(N, "two listings at once", na * 1000 + nb);
    sys_close(a);
    sys_close(b);

    /* A 255-byte name. */
    fd = file(P("/host/long"), C2O_O_READ);
    if ((r = sys_readdir(fd, &e)) != 1 || e.name_len != 255) fail(N, "the 255-byte name", r == 1 ? (long)e.name_len : r);
    sys_close(fd);
    char path[300] = "/host/long/";
    memcpy(path + 11, e.name, 255);
    long lf = sys_open(path, 11 + 255, C2O_O_READ);
    if (lf < 0) fail(N, "open the 255-byte name", lf);
    sys_close(lf);

    /* A FIFO on the Mac can't be opened through /host (it would hold a request). */
    if ((r = sys_open(P("/host/special/fifo"), C2O_O_READ)) != C2O_EINVAL) fail(N, "a FIFO's open", r);
    if ((r = sys_open(P("/host/missing"), C2O_O_READ)) != C2O_ENOENT) fail(N, "a missing file", r);
    struct c2o_statfs fs;
    if ((r = sys_statfs(P("/host/hello.txt"), &fs)) || fs.kind != C2O_FSK_9P || !fs.total_bytes || !fs.block_size)
        fail(N, "statfs", r);
    print("c2o: user: hosttest: read the Mac's files: hello.txt, 1 MiB, 300 names, statx, statfs ok\n");
}

static void writes(void) {
    long r;
    if ((r = sys_mkdir(P("/host/out"))) != 0) fail(N, "mkdir out", r);
    if ((r = sys_mkdir(P("/host/out"))) != C2O_EEXIST) fail(N, "mkdir twice", r);
    put(P("/host/out/result.txt"), "written by C2O\n", 15);
    for (uint64_t i = 0; i < 512 * 1024; i++) buf[i] = out_byte(i);
    put(P("/host/out/big.out"), buf, 512 * 1024);
    memset(buf, 0, sizeof buf);
    long fd = file(P("/host/out/big.out"), C2O_O_READ);
    if ((r = read_all(fd, buf, sizeof buf)) != 512 * 1024) fail(N, "big.out back", r);
    for (uint64_t i = 0; i < 512 * 1024; i++)
        if (buf[i] != out_byte(i)) fail(N, "big.out byte", (long)i);
    sys_close(fd);
    if ((r = sys_open(P("/host/out/result.txt"), C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL)) != C2O_EEXIST)
        fail(N, "exclusive create of an existing file", r);

    /* Rename, and rename without replacing. */
    put(P("/host/out/tmp"), "t", 1);
    put(P("/host/out/keep"), "k", 1);
    if ((r = sys_rename(P("/host/out/tmp"), P("/host/out/keep"), C2O_RENAME_NOREPLACE)) != C2O_EEXIST)
        fail(N, "rename without replacing", r);
    if ((r = sys_rename(P("/host/out/tmp"), P("/host/out/final"), 0))) fail(N, "rename", r);
    if (sys_statx(P("/host/out/tmp"), 0, &(struct c2o_statx){ 0 }) != C2O_ENOENT) fail(N, "the old name stayed", 0);
    if ((r = sys_rename(P("/host/out/keep"), P("/host/out/final"), 0))) fail(N, "rename over a file", r);

    /* Symbolic links. */
    if ((r = sys_symlink(P("final"), P("/host/out/ln")))) fail(N, "symlink", r);
    char t[32];
    if ((r = sys_readlink(P("/host/out/ln"), t, sizeof t)) != 5 || memcmp(t, "final", 5)) fail(N, "readlink", r);
    struct c2o_statx st;
    if ((r = sys_statx(P("/host/out/ln"), C2O_AT_NOFOLLOW, &st)) || st.type != C2O_T_LINK) fail(N, "lstat", r);
    fd = file(P("/host/out/ln"), C2O_O_READ);
    if ((r = read_all(fd, buf, 16)) != 1 || buf[0] != 'k') fail(N, "read through the link", r);
    sys_close(fd);

    /* Remove files and directories. */
    put(P("/host/out/gone"), "g", 1);
    if ((r = sys_unlink(P("/host/out/gone")))) fail(N, "unlink", r);
    if ((r = sys_open(P("/host/out/gone"), C2O_O_READ)) != C2O_ENOENT) fail(N, "unlinked file still there", r);
    if ((r = sys_mkdir(P("/host/out/d")))) fail(N, "mkdir d", r);
    put(P("/host/out/d/x"), "x", 1);
    if ((r = sys_unlink(P("/host/out/d"))) != C2O_ENOTEMPTY) fail(N, "remove a full directory", r);
    if ((r = sys_unlink(P("/host/out/d/x"))) || (r = sys_unlink(P("/host/out/d")))) fail(N, "remove a directory", r);

    /* Modes, sizes, appends. */
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 0600 };
    if ((r = sys_setattr(P("/host/out/result.txt"), 0, &a))) fail(N, "chmod", r);
    if ((r = sys_statx(P("/host/out/result.txt"), 0, &st)) || st.mode != 0600) fail(N, "the mode", (long)st.mode);
    put(P("/host/out/trunc"), buf, 100);
    fd = file(P("/host/out/trunc"), C2O_O_WRITE);
    if ((r = sys_ftruncate(fd, 10)) || size_of(P("/host/out/trunc")) != 10) fail(N, "ftruncate", r);
    sys_close(fd);
    put(P("/host/out/app"), "a", 1);
    fd = file(P("/host/out/app"), C2O_O_WRITE | C2O_O_APPEND);
    if (sys_write(fd, "bc", 2) != 2 || sys_write(fd, "d", 1) != 1) fail(N, "append", 0);
    sys_close(fd);
    fd = file(P("/host/out/app"), C2O_O_READ);
    if ((r = read_all(fd, buf, 16)) != 4 || memcmp(buf, "abcd", 4)) fail(N, "appended file", r);
    sys_close(fd);
    struct c2o_setattr fl = { .mask = C2O_SET_FLAGS, .flags = C2O_ATTR_HIDDEN };
    if ((r = sys_setattr(P("/host/out/app"), 0, &fl)) != C2O_EINVAL) fail(N, "flags the host can't keep", r);
    print("c2o: user: hosttest: wrote to the Mac: files, 512 KiB, exclusive create, rename, links, removes, modes, sizes, appends ok\n");
}

static void read_only(void) {
    long r;
    long fd = file(P("/host/hello.txt"), C2O_O_READ);
    if ((r = read_all(fd, buf, sizeof buf)) != 19) fail(N, "read", r);
    sys_close(fd);
    if ((r = sys_mkdir(P("/host/out"))) != C2O_EROFS) fail(N, "mkdir on a read-only share", r);
    if ((r = sys_open_mode(P("/host/new"), C2O_O_WRITE | C2O_O_CREATE, 0644)) != C2O_EROFS) fail(N, "create", r);
    if ((r = sys_unlink(P("/host/hello.txt"))) != C2O_EROFS) fail(N, "unlink", r);
    fd = sys_open(P("/host/hello.txt"), C2O_O_WRITE);
    if (fd >= 0) {
        if ((r = sys_write(fd, "x", 1)) != C2O_EROFS) fail(N, "write", r);
        sys_close(fd);
    } else if (fd != C2O_EROFS) {
        fail(N, "open for writing", fd);
    }
    print("c2o: user: hosttest: read-only share: reads work, changes are EROFS ok\n");
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "ro")) {
        read_only();
        return 0;
    }
    reads();
    writes();
    return 0;
}
