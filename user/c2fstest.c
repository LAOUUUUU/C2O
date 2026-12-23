/* Disk lane D4 (decision 027): a c2fs volume tools/c2fs.py made, mounted
 * read-only at /data. Our own code. The boot case fills a host folder
 * first (hello.txt mode 0640, big.bin: 1 MiB where byte i is
 * (i * 7 + (i >> 11)) & 0xff, many/ with f000-f299, long/ with one 255-byte
 * name, ln -> hello.txt) and makes the volume from it.
 *   c2fstest        everything reads back; every change is EROFS
 *   c2fstest fold   the same volume made with --fold: other spellings find the names
 *   c2fstest badino the same volume with hello.txt's inode damaged: the listing goes on */
#include "c2o.h"

#define N "c2fstest"

static uint8_t buf[300 * 1024];

static long read_all(long fd, uint8_t *p, uint64_t cap) {
    uint64_t done = 0;
    for (;;) {
        long r = sys_read(fd, p + done, cap - done);
        if (r < 0) return r;
        if (r == 0 || done + (uint64_t)r == cap) return (long)(done + (uint64_t)r);
        done += (uint64_t)r;
    }
}

static long file(const char *path, size_t len) {
    long fd = sys_open(path, len, C2O_O_READ);
    if (fd < 0) fail(N, path, fd);
    return fd;
}

/* /data listed: each name's size is its file's, 0 for a directory. With a
 * damaged hello.txt inode that entry says 0 and the others are unchanged. */
static void listing_sizes(int damaged) {
    static const struct {
        const char *name;
        uint64_t size;
    } want[] = { { "hello.txt", 19 }, { "big.bin", 1 << 20 }, { "ln", 9 }, { "many", 0 }, { "long", 0 }, { "special", 0 } };
    enum { NW = sizeof want / sizeof want[0] };
    long fd = file(P("/data")), r;
    struct c2o_dirent e;
    int seen = 0, k;
    while ((r = sys_readdir(fd, &e)) == 1) {
        for (k = 0; k < NW; k++)
            if (e.name_len == strlen(want[k].name) && !memcmp(e.name, want[k].name, e.name_len)) break;
        if (k == NW) fail(N, "a name in /data", 0);
        if (e.size != (damaged && !k ? 0 : want[k].size)) fail(N, want[k].name, (long)e.size);
        seen++;
    }
    if (r || seen != NW) fail(N, "the listing of /data", r ? r : seen);
    sys_close(fd);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "badino")) {
        struct c2o_statx bad;
        long e = sys_statx(P("/data/hello.txt"), 0, &bad);
        if (e != C2O_EIO) fail(N, "statx of a damaged inode", e);
        listing_sizes(1);
        print("c2o: user: c2fstest: a damaged inode: listed with size 0, the listing went on ok\n");
        return 0;
    }
    int fold = argc > 1 && !strcmp(argv[1], "fold");
    long r;
    long fd = file(P("/data/hello.txt"));
    if ((r = read_all(fd, buf, sizeof buf)) != 19 || memcmp(buf, "hello from the Mac\n", 19)) fail(N, "hello.txt", r);
    sys_close(fd);
    struct c2o_statx st;
    if ((r = sys_statx(P("/data/hello.txt"), 0, &st)) || st.type != C2O_T_FILE || st.mode != 0640 || st.size != 19 ||
        !st.mtime_ns || !st.ino)
        fail(N, "statx hello.txt", r ? r : (long)st.mode);

    /* 1 MiB, every byte. */
    fd = file(P("/data/big.bin"));
    for (uint64_t at = 0; at < (1 << 20);) {
        if ((r = read_all(fd, buf, sizeof buf)) <= 0) fail(N, "big.bin", r);
        for (long i = 0; i < r; i++)
            if (buf[i] != (uint8_t)(((at + (uint64_t)i) * 7 + ((at + (uint64_t)i) >> 11)) & 0xff)) fail(N, "big.bin byte", (long)(at + (uint64_t)i));
        at += (uint64_t)r;
    }
    if (sys_seek(fd, 0, C2O_SEEK_END) != 1 << 20) fail(N, "big.bin size", 0);
    sys_close(fd);

    /* 300 names, each once. */
    static uint8_t seen[300];
    fd = file(P("/data/many"));
    struct c2o_dirent e;
    int n = 0;
    while ((r = sys_readdir(fd, &e)) == 1) {
        int k = (e.name[1] - '0') * 100 + (e.name[2] - '0') * 10 + (e.name[3] - '0');
        if (e.name_len != 4 || e.name[0] != 'f' || k < 0 || k >= 300 || seen[k]++) fail(N, "an entry in many/", k);
        n++;
    }
    if (r || n != 300) fail(N, "many/", n);
    /* Back to entry 5 and on: the same names as the first pass gave there. */
    struct c2o_dirent at5, again;
    if ((r = sys_seek(fd, 5, C2O_SEEK_SET)) != 5 || (r = sys_readdir(fd, &at5)) != 1) fail(N, "seek back in many/", r);
    if ((r = sys_seek(fd, 0, C2O_SEEK_SET)) != 0) fail(N, "rewind many/", r);
    for (int i = 0; i < 6; i++)
        if ((r = sys_readdir(fd, &again)) != 1) fail(N, "many/ again", r);
    if (again.name_len != at5.name_len || memcmp(again.name, at5.name, at5.name_len)) fail(N, "entry 5 twice", 0);
    sys_close(fd);
    fd = file(P("/data/long"));
    if ((r = sys_readdir(fd, &e)) != 1 || e.name_len != 255) fail(N, "the 255-byte name", r);
    sys_close(fd);

    listing_sizes(0);

    /* The link. */
    char t[32];
    if ((r = sys_readlink(P("/data/ln"), t, sizeof t)) != 9 || memcmp(t, "hello.txt", 9)) fail(N, "readlink", r);
    fd = file(P("/data/ln"));
    if ((r = read_all(fd, buf, 64)) != 19) fail(N, "read through the link", r);
    sys_close(fd);
    if ((r = sys_open(P("/data/nope"), C2O_O_READ)) != C2O_ENOENT) fail(N, "a missing name", r);

    /* The volume says what it is. */
    struct c2o_statfs fs;
    if ((r = sys_statfs(P("/data/hello.txt"), &fs)) || fs.kind != C2O_FSK_C2FS || !(fs.flags & C2O_FS_RDONLY) ||
        !!(fs.flags & C2O_FS_FOLD) != fold || fs.block_size != 4096 || !fs.total_bytes || fs.name_max != 255)
        fail(N, "statfs", r ? r : (long)fs.flags);

    /* Read-only: every change refused. */
    if ((r = sys_mkdir(P("/data/x"))) != C2O_EROFS) fail(N, "mkdir", r);
    if ((r = sys_open_mode(P("/data/new"), C2O_O_WRITE | C2O_O_CREATE, 0644)) != C2O_EROFS) fail(N, "create", r);
    if ((r = sys_unlink(P("/data/hello.txt"))) != C2O_EROFS) fail(N, "unlink", r);
    if ((r = sys_rename(P("/data/hello.txt"), P("/data/h2"), 0)) != C2O_EROFS) fail(N, "rename", r);
    if ((r = sys_symlink(P("x"), P("/data/l2"))) != C2O_EROFS) fail(N, "symlink", r);
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 0600 };
    if ((r = sys_setattr(P("/data/hello.txt"), 0, &a)) != C2O_EROFS) fail(N, "chmod", r);
    fd = sys_open(P("/data/hello.txt"), C2O_O_WRITE);
    if (fd >= 0) {
        if ((r = sys_write(fd, "x", 1)) != C2O_EROFS) fail(N, "write", r);
        sys_close(fd);
    } else if (fd != C2O_EROFS) {
        fail(N, "open for writing", fd);
    }

    if (fold) {
        fd = file(P("/data/HELLO.TXT"));
        sys_close(fd);
        fd = file(P("/data/MANY/F123"));
        sys_close(fd);
        print("c2o: user: c2fstest: a folding volume: other spellings find the names ok\n");
    }
    print("c2o: user: c2fstest: read the volume: hello.txt, 1 MiB, 300 names, a 255-byte name, a link, statx, statfs; changes are EROFS ok\n");
    return 0;
}
