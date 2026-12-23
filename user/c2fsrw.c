/* Disk lane D5 (decision 027): a c2fs volume mounted read-write at /data
 * (the D4 volume tools/c2fs.py made: hello.txt, big.bin, many/, long/, ln).
 * Our own code.
 *   c2fsrw          every kind of change, read back; links (call 76),
 *                   fsync (72), sync (73); leaves /data/keep/ for the next boot
 *   c2fsrw again    the next boot: /data/keep/ is as the last one left it
 *   c2fsrw dirty    a synced file and an unsynced one, then the kernel
 *                   powers off without closing the volume
 *   c2fsrw replayed the boot after that: the synced file is whole */
#include "c2o.h"

#define N "c2fsrw"

static uint8_t buf[256 * 1024];

static uint8_t pat(uint64_t i, uint64_t seed) { return (uint8_t)((i * 31 + (i >> 9) + seed * 101) & 0xff); }

static long read_all(long fd, uint8_t *p, uint64_t cap) {
    uint64_t done = 0;
    for (;;) {
        long r = sys_read(fd, p + done, cap - done);
        if (r < 0) return r;
        if (r == 0 || done + (uint64_t)r == cap) return (long)(done + (uint64_t)r);
        done += (uint64_t)r;
    }
}

/* A file of n bytes of pattern seed, written in pieces of step. */
static void put_file(const char *path, size_t len, uint64_t n, uint64_t seed, uint64_t step) {
    long fd = sys_open_mode(path, len, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, 0644), r;
    if (fd < 0) fail(N, path, fd);
    for (uint64_t at = 0; at < n;) {
        uint64_t c = n - at < step ? n - at : step;
        if (c > sizeof buf) c = sizeof buf;
        for (uint64_t i = 0; i < c; i++) buf[i] = pat(at + i, seed);
        if ((r = sys_write(fd, buf, c)) != (long)c) fail(N, "write", r);
        at += c;
    }
    sys_close(fd);
}

static void check_file(const char *path, size_t len, uint64_t n, uint64_t seed) {
    long fd = sys_open(path, len, C2O_O_READ), r;
    if (fd < 0) fail(N, path, fd);
    for (uint64_t at = 0; at < n;) {
        if ((r = read_all(fd, buf, sizeof buf)) <= 0) fail(N, path, r);
        for (long i = 0; i < r; i++)
            if (buf[i] != pat(at + (uint64_t)i, seed)) fail(N, path, (long)(at + (uint64_t)i));
        at += (uint64_t)r;
    }
    if ((r = sys_read(fd, buf, 1)) != 0) fail(N, "past the end", r);
    sys_close(fd);
}

/* The size dir's listing gives for name (a failure if it isn't listed). */
static uint64_t listed(const char *dir, size_t len, const char *name) {
    long fd = sys_open(dir, len, C2O_O_READ), r;
    if (fd < 0) fail(N, dir, fd);
    struct c2o_dirent e;
    while ((r = sys_readdir(fd, &e)) == 1)
        if (e.name_len == strlen(name) && !memcmp(e.name, name, e.name_len)) {
            sys_close(fd);
            return e.size;
        }
    fail(N, name, r);
    return 0;
}

/* Listings give the sizes stat gives: at once after a write, with the file
 * still open; 0 for a directory. */
static void listing_check(void) {
    long r;
    if ((r = sys_mkdir(P("/data/ls"))) || (r = sys_mkdir(P("/data/ls/d"))) || (r = sys_mkdir(P("/data/ls/d/x"))))
        fail(N, "mkdir ls", r);
    long fd = sys_open_mode(P("/data/ls/f"), C2O_O_WRITE | C2O_O_CREATE, 0644);
    if (fd < 0) fail(N, "ls/f", fd);
    uint64_t n = listed(P("/data/ls"), "f");
    if (n) fail(N, "a new file's size listed", (long)n);
    if ((r = sys_write(fd, buf, 100)) != 100) fail(N, "write ls/f", r);
    if ((n = listed(P("/data/ls"), "f")) != 100) fail(N, "size listed after a write", (long)n);
    if ((r = sys_write(fd, buf, 9000)) != 9000) fail(N, "write ls/f", r);
    if ((n = listed(P("/data/ls"), "f")) != 9100) fail(N, "size listed after a second write", (long)n);
    sys_close(fd);
    if ((n = listed(P("/data/ls"), "d")) != 0) fail(N, "a directory's size listed", (long)n);
    if ((r = sys_unlink(P("/data/ls/f"))) || (r = sys_unlink(P("/data/ls/d/x"))) || (r = sys_unlink(P("/data/ls/d"))) ||
        (r = sys_unlink(P("/data/ls"))))
        fail(N, "remove ls", r);
}

static void keep_check(void) {
    check_file(P("/data/keep/a.bin"), 300000, 1);
    check_file(P("/data/keep/renamed"), 5000, 2);
    check_file(P("/data/keep/linked"), 5000, 2);
    struct c2o_statx a, b;
    long r;
    if ((r = sys_statx(P("/data/keep/renamed"), 0, &a)) || (r = sys_statx(P("/data/keep/linked"), 0, &b)) ||
        a.ino != b.ino || a.nlink != 2 || a.mode != 0600)
        fail(N, "the linked pair", r ? r : (long)a.nlink);
    if ((r = sys_statx(P("/data/keep/holes"), 0, &a)) || a.size != (5ull << 20) + 3 || a.alloc > 64 * 1024)
        fail(N, "the sparse file", r ? r : (long)a.alloc);
    long fd = sys_open(P("/data/keep/holes"), C2O_O_READ);
    if (fd < 0 || sys_seek(fd, 5 << 20, C2O_SEEK_SET) != 5 << 20 || read_all(fd, buf, 16) != 3 || memcmp(buf, "end", 3))
        fail(N, "the sparse file's end", fd);
    sys_close(fd);
    char t[16];
    if ((r = sys_readlink(P("/data/keep/sym"), t, sizeof t)) != 5 || memcmp(t, "a.bin", 5)) fail(N, "the link", r);
    if ((r = sys_statx(P("/data/keep/gone"), 0, &a)) != C2O_ENOENT) fail(N, "a removed name", r);
    if ((r = sys_statx(P("/data/hello.txt"), 0, &a)) || a.size != 19) fail(N, "hello.txt", r);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    long r, fd;
    struct c2o_statx st;
    if (!strcmp(mode, "again")) {
        keep_check();
        print("c2o: user: c2fsrw: the last boot's files are all here ok\n");
        return 0;
    }
    if (!strcmp(mode, "dirty")) {
        put_file(P("/data/synced.bin"), 200000, 7, 4096);
        fd = sys_open(P("/data/synced.bin"), C2O_O_READ);
        if (fd < 0 || (r = sys_fsync(fd, 0))) fail(N, "fsync", fd < 0 ? fd : r);
        sys_close(fd);
        put_file(P("/data/bysync.bin"), 50000, 6, 4096);
        if ((r = sys_sync())) fail(N, "sync", r);
        put_file(P("/data/later.bin"), 100000, 8, 4096);
        print("c2o: user: c2fsrw: one file synced, one not ok\n");
        return 0;
    }
    if (!strcmp(mode, "replayed")) {
        check_file(P("/data/synced.bin"), 200000, 7);
        check_file(P("/data/bysync.bin"), 50000, 6);                /* sync, not fsync, made it last */
        if ((r = sys_statx(P("/data/later.bin"), 0, &st)) && r != C2O_ENOENT) fail(N, "the unsynced file", r);
        put_file(P("/data/after.bin"), 10000, 9, 4096);
        print("c2o: user: c2fsrw: the synced file came back whole; the volume takes changes ok\n");
        return 0;
    }

    struct c2o_statfs fs, fs2;
    if ((r = sys_statfs(P("/data"), &fs)) || fs.kind != C2O_FSK_C2FS || (fs.flags & C2O_FS_RDONLY))
        fail(N, "statfs: read-write", r ? r : (long)fs.flags);

    /* Files of many sizes, written in odd pieces, then read back. */
    if ((r = sys_mkdir(P("/data/keep")))) fail(N, "mkdir", r);
    if ((r = sys_mkdir(P("/data/keep"))) != C2O_EEXIST) fail(N, "mkdir twice", r);
    static const uint64_t sizes[] = { 0, 1, 4095, 4096, 4097, 65536 + 7, 300000 };
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        put_file(P("/data/keep/s.bin"), sizes[i], i + 10, 1000 + i * 333);
        check_file(P("/data/keep/s.bin"), sizes[i], i + 10);
    }
    put_file(P("/data/keep/a.bin"), 300000, 1, 7777);
    check_file(P("/data/keep/a.bin"), 300000, 1);

    /* Overwrite in the middle, append, truncate down and up. */
    fd = sys_open(P("/data/keep/s.bin"), C2O_O_READ | C2O_O_WRITE);
    if (fd < 0 || sys_seek(fd, 100000, C2O_SEEK_SET) != 100000 || sys_write(fd, "MID", 3) != 3) fail(N, "overwrite", fd);
    if ((r = sys_ftruncate(fd, 5000)) || (r = sys_fstatx(fd, &st)) || st.size != 5000) fail(N, "truncate down", r);
    if ((r = sys_ftruncate(fd, 9000)) || sys_seek(fd, 4990, C2O_SEEK_SET) != 4990 || read_all(fd, buf, 4100) != 4010)
        fail(N, "truncate up", r);
    for (int i = 10; i < 4010; i++)
        if (buf[i]) fail(N, "the grown part is zeros", i);
    sys_close(fd);
    fd = sys_open(P("/data/keep/s.bin"), C2O_O_WRITE | C2O_O_APPEND);
    if (fd < 0 || sys_write(fd, "tail", 4) != 4 || (r = sys_fstatx(fd, &st)) || st.size != 9004) fail(N, "append", fd);
    sys_close(fd);

    /* A sparse file: 5 MiB of hole, 3 bytes. */
    fd = sys_open_mode(P("/data/keep/holes"), C2O_O_WRITE | C2O_O_CREATE, 0644);
    if (fd < 0 || sys_seek(fd, 5 << 20, C2O_SEEK_SET) != 5 << 20 || sys_write(fd, "end", 3) != 3) fail(N, "sparse", fd);
    sys_close(fd);

    /* Rename: over a name, NOREPLACE, a directory, under itself. */
    put_file(P("/data/keep/one"), 5000, 2, 999);
    put_file(P("/data/keep/two"), 10, 3, 999);
    if ((r = sys_rename(P("/data/keep/one"), P("/data/keep/two"), C2O_RENAME_NOREPLACE)) != C2O_EEXIST) fail(N, "noreplace", r);
    if ((r = sys_rename(P("/data/keep/one"), P("/data/keep/two"), 0))) fail(N, "rename over", r);
    if ((r = sys_statx(P("/data/keep/one"), 0, &st)) != C2O_ENOENT) fail(N, "the old name", r);
    if ((r = sys_rename(P("/data/keep/two"), P("/data/keep/renamed"), 0))) fail(N, "rename", r);
    if ((r = sys_mkdir(P("/data/keep/d"))) || (r = sys_mkdir(P("/data/keep/d/e")))) fail(N, "mkdir d/e", r);
    if ((r = sys_rename(P("/data/keep/d"), P("/data/keep/d/e/f"), 0)) != C2O_EINVAL) fail(N, "under itself", r);
    if ((r = sys_rename(P("/data/keep/d/e"), P("/data/e2"), 0))) fail(N, "move a directory", r);
    if ((r = sys_unlink(P("/data/keep/d")))) fail(N, "rmdir", r);
    if ((r = sys_unlink(P("/data/e2")))) fail(N, "rmdir moved", r);
    if ((r = sys_unlink(P("/data/many"))) != C2O_ENOTEMPTY) fail(N, "rmdir not empty", r);

    /* Hard links (call 76). */
    if ((r = sys_link(P("/data/keep/renamed"), P("/data/keep/linked")))) fail(N, "link", r);
    if ((r = sys_link(P("/data/keep/renamed"), P("/data/keep/linked"))) != C2O_EEXIST) fail(N, "link twice", r);
    if ((r = sys_link(P("/data/keep"), P("/data/keep2"))) != C2O_EISDIR) fail(N, "link a directory", r);
    if ((r = sys_link(P("/data/keep/renamed"), P("/tmp/x"))) != C2O_EXDEV) fail(N, "link across", r);
    if ((r = sys_link(P("/data/nope"), P("/data/keep/x"))) != C2O_ENOENT) fail(N, "link a missing file", r);
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 0600 };
    if ((r = sys_setattr(P("/data/keep/linked"), 0, &a))) fail(N, "chmod", r);
    /* U1: append-only has its own bit on the disk, and comes back as the call's */
    struct c2o_setattr fl = { .mask = C2O_SET_FLAGS, .flags = C2O_ATTR_APPEND | C2O_ATTR_HIDDEN };
    struct c2o_statx fx;
    if ((r = sys_setattr(P("/data/keep/linked"), 0, &fl)) || (r = sys_statx(P("/data/keep/linked"), 0, &fx)) ||
        (r = fx.flags) != (C2O_ATTR_APPEND | C2O_ATTR_HIDDEN))
        fail(N, "append-only flag", r);
    fl.flags = 0;
    if ((r = sys_setattr(P("/data/keep/linked"), 0, &fl)) || (r = sys_statx(P("/data/keep/linked"), 0, &fx)) || (r = fx.flags))
        fail(N, "flags cleared", r);
    if ((r = sys_statx(P("/data/keep/renamed"), 0, &st)) || st.nlink != 2 || st.mode != 0600) fail(N, "link count", r);
    if ((r = sys_symlink(P("a.bin"), P("/data/keep/sym")))) fail(N, "symlink", r);

    /* A removed file that is still open keeps its data until closed. */
    put_file(P("/data/keep/gone"), 70000, 5, 4096);
    fd = sys_open(P("/data/keep/gone"), C2O_O_READ);
    if ((r = sys_statfs(P("/data"), &fs))) fail(N, "statfs", r);
    if (fd < 0 || (r = sys_unlink(P("/data/keep/gone")))) fail(N, "unlink an open file", fd < 0 ? fd : r);
    if ((r = read_all(fd, buf, sizeof buf)) != 70000 || buf[69999] != pat(69999, 5)) fail(N, "read after unlink", r);
    sys_close(fd);
    if ((r = sys_statfs(P("/data"), &fs2)) || fs2.free_bytes < fs.free_bytes + 65536) fail(N, "space back at close", r);

    /* 400 names in one directory, then most of them gone again. */
    if ((r = sys_mkdir(P("/data/lots")))) fail(N, "mkdir lots", r);
    char name[40] = "/data/lots/n000-with-a-longer-tail";
    for (int i = 0; i < 400; i++) {
        name[12] = (char)('0' + i / 100), name[13] = (char)('0' + i / 10 % 10), name[14] = (char)('0' + i % 10);
        fd = sys_open_mode(name, 34, C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL, 0644);
        if (fd < 0) fail(N, "create in lots", fd);
        sys_close(fd);
    }
    fd = sys_open(P("/data/lots"), C2O_O_READ);
    struct c2o_dirent e;
    int n = 0;
    while ((r = sys_readdir(fd, &e)) == 1) n++;
    sys_close(fd);
    if (r || n != 400) fail(N, "400 names", n);
    for (int i = 0; i < 400; i++) {
        if (i % 50 == 0) continue;
        name[12] = (char)('0' + i / 100), name[13] = (char)('0' + i / 10 % 10), name[14] = (char)('0' + i % 10);
        if ((r = sys_unlink(name, 34))) fail(N, "unlink in lots", r);
    }
    if ((r = sys_statx(P("/data/lots/n350-with-a-longer-tail"), 0, &st))) fail(N, "a name kept", r);

    listing_check();

    /* fsync (72) and sync (73). */
    fd = sys_open(P("/data/keep/a.bin"), C2O_O_READ);
    if ((r = sys_fsync(fd, 0)) || (r = sys_fsync(fd, C2O_FSYNC_DATA))) fail(N, "fsync", r);
    if ((r = sys_fsync(fd, 4)) != C2O_EINVAL) fail(N, "fsync flags", r);
    sys_close(fd);
    if ((r = sys_fsync(99, 0)) != C2O_EBADF) fail(N, "fsync a closed fd", r);
    if ((r = c2o_syscall(SYS_SYNC, 1, 0, 0)) != C2O_EINVAL) fail(N, "sync flags", r);
    if ((r = sys_sync())) fail(N, "sync", r);

    keep_check();
    print("c2o: user: c2fsrw: files of 0-300000 bytes, overwrite, append, truncate, a sparse file, rename, link, "
          "an open removed file, 400 names, fsync, sync ok\n");
    return 0;
}
