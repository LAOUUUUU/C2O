/* Host tests for K10's VFS (decision 024): long names and paths, symbolic
 * links, rename, owners/modes/times, ftruncate, statfs, case-insensitive
 * mounts, per-view overlays; then a fuzzer with rename running random
 * case spellings on a folding mount (and exact ones on a plain mount)
 * against a model. On the real kernel heap and page allocator over a
 * malloc'd arena, under ASan/UBSan. Our own code. */
#include "check.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "pmm.h"
#include "vfs.h"

#define MiB (1024ull * 1024)
#define S(p) (p), strlen(p)

void panic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    abort();
}

static int lock_depth;
void kmutex_lock(struct kmutex *m) { CHECK(!m->locked); m->locked = 1; lock_depth++; }
void kmutex_unlock(struct kmutex *m) { CHECK(m->locked); m->locked = 0; lock_depth--; }
int kmutex_held(const struct kmutex *m) { return m->locked; }

static const void *cur_view;
const void *vfs_view(void) { return cur_view; }
const struct cred *vfs_cred(void) { return 0; }
static int64_t fake_now = 1700000000ll * 1000000000ll;
int64_t clock_file_ns(void) { return fake_now; }

static int open_(const char *cwd, const char *p, unsigned fl, struct file **f) { return vfs_open(cwd, S(p), fl, f); }
static long wr(struct file *f, const void *b, size_t n) { struct iobuf io = IOBUF_KERNEL(b); return vfs_write(f, &io, n); }
static long rd(struct file *f, void *b, size_t n) { struct iobuf io = IOBUF_KERNEL(b); return vfs_read(f, &io, n); }

static int put_file(const char *p, const char *text) {
    struct file *f;
    int r = open_("/", p, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, &f);
    if (r) return r;
    long w = wr(f, text, strlen(text));
    vfs_close(f);
    return w == (long)strlen(text) ? 0 : -100;
}

static const char *get_file(const char *cwd, const char *p) {
    static char buf[4096];
    struct file *f;
    int r = open_(cwd, p, C2O_O_READ, &f);
    if (r) { snprintf(buf, sizeof buf, "error %d", r); return buf; }
    long n = rd(f, buf, sizeof buf - 1);
    vfs_close(f);
    buf[n < 0 ? 0 : n] = 0;
    return buf;
}

/* The names in a directory, joined by spaces, in listing order. */
static const char *list(const char *p) {
    static char out[8192];
    struct file *f;
    out[0] = 0;
    int r = open_("/", p, C2O_O_READ, &f);
    if (r) { snprintf(out, sizeof out, "error %d", r); return out; }
    struct c2o_dirent e;
    while (vfs_readdir(f, &e) == 1) {
        if (out[0]) strcat(out, " ");
        strcat(out, e.name);
    }
    vfs_close(f);
    return out;
}

static int type_of(const char *p, unsigned flags) {
    struct c2o_statx x;
    int r = vfs_statx("/", S(p), flags, &x);
    return r ? r : (int)x.type;
}

static void rm_rf(const char *p) {
    struct c2o_statx x;
    if (vfs_statx("/", S(p), C2O_AT_NOFOLLOW, &x)) return;
    if (x.type == C2O_T_DIR) {
        struct file *f;
        if (open_("/", p, C2O_O_READ, &f)) return;
        char (*names)[C2O_NAME_MAX + 1] = malloc(256 * sizeof *names);
        int n = 0;
        struct c2o_dirent e;
        while (n < 256 && vfs_readdir(f, &e) == 1) strcpy(names[n++], e.name);
        vfs_close(f);
        char *sub = malloc(C2O_PATH_MAX + C2O_NAME_MAX + 2);
        for (int i = 0; i < n; i++) {
            snprintf(sub, C2O_PATH_MAX + C2O_NAME_MAX + 2, "%s/%s", strcmp(p, "/") ? p : "", names[i]);
            rm_rf(sub);
        }
        free(sub);
        free(names);
    }
    if (strcmp(p, "/")) CHECK(vfs_unlink("/", S(p)) == 0);
}

/* ---- limits ---- */
static void test_limits(void) {
    char name[C2O_NAME_MAX + 2];
    memset(name, 'L', C2O_NAME_MAX);
    name[C2O_NAME_MAX] = 0;
    char p[C2O_NAME_MAX + 8];
    snprintf(p, sizeof p, "/fz/%s", name);
    CHECK(put_file(p, "long") == 0);
    CHECK_STR(list("/fz"), name);
    CHECK_STR(get_file("/", p), "long");
    CHECK(vfs_unlink("/", S(p)) == 0);
    name[C2O_NAME_MAX] = 'L';
    name[C2O_NAME_MAX + 1] = 0;
    struct file *f;
    CHECK(vfs_open("/", name, C2O_NAME_MAX + 1, C2O_O_WRITE | C2O_O_CREATE, &f) == C2O_ENAMETOOLONG);

    /* a 4,000-byte deep path: 16 directories of 249 bytes */
    static char deep[C2O_PATH_MAX];
    size_t n = 0;
    for (int i = 0; i < 16; i++) {
        deep[n++] = '/';
        memset(deep + n, 'a' + i, 248);
        n += 248;
        deep[n] = 0;
        CHECK(vfs_mkdir("/", deep, n) == 0);
    }
    CHECK(n == 16 * 249);
    memcpy(deep + n, "/file", 6);
    CHECK(put_file(deep, "deep") == 0);
    CHECK_STR(get_file("/", deep), "deep");
    char *cwd = malloc(C2O_PATH_MAX);
    deep[n] = 0;
    CHECK(vfs_resolve_dir("/", deep, n, cwd) == 0 && !strcmp(cwd, deep));
    CHECK_STR(get_file(cwd, "file"), "deep");
    /* past 4,095 bytes: refused */
    static char longer[C2O_PATH_MAX + 300];
    snprintf(longer, sizeof longer, "%s/%0200d", deep, 0);
    CHECK(vfs_mkdir("/", S(longer)) == C2O_ENAMETOOLONG);
    free(cwd);
    char first[260];
    first[0] = '/';
    memset(first + 1, 'a', 248);
    first[249] = 0;
    rm_rf(first);
}

/* ---- symbolic links ---- */
static void test_links(void) {
    struct file *f;
    char b[C2O_PATH_MAX];
    CHECK(vfs_mkdir("/", S("/s")) == 0 && vfs_mkdir("/", S("/s/d")) == 0);
    CHECK(put_file("/s/d/file", "target") == 0);
    CHECK(vfs_symlink("/", S("/s/d/file"), S("/s/abs")) == 0);
    CHECK(vfs_symlink("/", S("d/file"), S("/s/rel")) == 0);
    CHECK(vfs_symlink("/", S("../s/d"), S("/s/dirlink")) == 0);
    CHECK(vfs_symlink("/", S("nowhere"), S("/s/dangling")) == 0);
    CHECK(vfs_symlink("/", S("x"), S("/s/abs")) == C2O_EEXIST);
    CHECK(vfs_symlink("/", "", 0, S("/s/empty")) == C2O_ENOENT);
    CHECK(vfs_symlink("/", "a\0b", 3, S("/s/nul")) == C2O_EINVAL);
    CHECK_STR(get_file("/", "/s/abs"), "target");
    CHECK_STR(get_file("/", "/s/rel"), "target");
    CHECK_STR(get_file("/s", "dirlink/file"), "target");
    CHECK_STR(get_file("/", "/s/dangling"), "error -5");
    CHECK(type_of("/s/abs", 0) == C2O_T_FILE && type_of("/s/abs", C2O_AT_NOFOLLOW) == C2O_T_LINK);
    CHECK(type_of("/s/dirlink", 0) == C2O_T_DIR);
    CHECK(vfs_readlink("/", S("/s/rel"), b, sizeof b) == 6 && !memcmp(b, "d/file", 6));
    CHECK(vfs_readlink("/", S("/s/rel"), b, 2) == 6 && !memcmp(b, "d/", 2));   /* the length, then a cut copy */
    CHECK(vfs_readlink("/", S("/s/d/file"), b, sizeof b) == C2O_EINVAL);
    CHECK(vfs_readlink("/", S("/s/nope"), b, sizeof b) == C2O_ENOENT);
    struct c2o_statx x;
    CHECK(vfs_statx("/", S("/s/rel"), C2O_AT_NOFOLLOW, &x) == 0 && x.size == 6 && x.mode == 0777);
    /* chdir through a link lands on the target's path */
    CHECK(vfs_resolve_dir("/", S("/s/dirlink"), b) == 0);
    CHECK_STR(b, "/s/d");
    /* ".." stays lexical: s/dirlink/.. is s, not the target's parent */
    CHECK(vfs_resolve_dir("/", S("/s/dirlink/.."), b) == 0);
    CHECK_STR(b, "/s");
    /* NOFOLLOW, EXCL and creating through a dangling link */
    CHECK(open_("/", "/s/abs", C2O_O_READ | C2O_O_NOFOLLOW, &f) == C2O_ELOOP);
    CHECK(open_("/", "/s/dangling", C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL, &f) == C2O_EEXIST);
    CHECK(open_("/", "/s/dangling", C2O_O_WRITE | C2O_O_CREATE, &f) == 0);
    CHECK(wr(f, "made", 4) == 4);
    vfs_close(f);
    CHECK_STR(get_file("/", "/s/nowhere"), "made");
    /* a link used as a directory that isn't one */
    CHECK(open_("/", "/s/abs/x", C2O_O_READ, &f) == C2O_ENOTDIR);
    /* loops: a link to itself, two links in a cycle, a chain of 40 (ok) and 41 */
    CHECK(vfs_symlink("/", S("self"), S("/s/self")) == 0);
    CHECK(open_("/", "/s/self", C2O_O_READ, &f) == C2O_ELOOP);
    CHECK(vfs_symlink("/", S("pong"), S("/s/ping")) == 0 && vfs_symlink("/", S("ping"), S("/s/pong")) == 0);
    CHECK(open_("/", "/s/ping/x", C2O_O_READ, &f) == C2O_ELOOP);
    CHECK(vfs_mkdir("/", S("/s/chain")) == 0);
    CHECK(put_file("/s/chain/l0", "end") == 0);
    for (int i = 1; i <= 41; i++) {
        char t[16], p[32];
        snprintf(t, sizeof t, "l%d", i - 1);
        snprintf(p, sizeof p, "/s/chain/l%d", i);
        CHECK(vfs_symlink("/", S(t), S(p)) == 0);
    }
    CHECK_STR(get_file("/", "/s/chain/l40"), "end");
    CHECK(open_("/", "/s/chain/l41", C2O_O_READ, &f) == C2O_ELOOP);
    /* unlink and rename act on the link, not its target */
    CHECK(vfs_unlink("/", S("/s/abs")) == 0);
    CHECK_STR(get_file("/", "/s/d/file"), "target");
    CHECK(vfs_rename("/", S("/s/rel"), S("/s/rel2"), 0) == 0);
    CHECK(type_of("/s/rel2", C2O_AT_NOFOLLOW) == C2O_T_LINK && type_of("/s/d/file", 0) == C2O_T_FILE);
    /* a link into a mount, and a target that makes the path too long */
    CHECK(vfs_symlink("/", S("/m2"), S("/s/tomount")) == 0);
    CHECK(vfs_statx("/", S("/s/tomount"), 0, &x) == 0 && x.dev == 2);
    static char tl[C2O_PATH_MAX];
    memset(tl, 'q', sizeof tl - 1);
    for (size_t i = 100; i < sizeof tl - 1; i += 100) tl[i] = '/';
    tl[C2O_PATH_MAX - 2] = 0;
    CHECK(vfs_symlink("/", tl, C2O_PATH_MAX - 2, S("/s/huge")) == 0);
    CHECK(open_("/", "/s/huge/more/and/more", C2O_O_READ, &f) == C2O_ENAMETOOLONG);
    CHECK(vfs_symlink("/", tl, C2O_PATH_MAX, S("/s/huge2")) == C2O_ENAMETOOLONG);
    rm_rf("/s");
}

/* ---- rename ---- */
static void test_rename(void) {
    struct file *f;
    CHECK(vfs_mkdir("/", S("/r")) == 0);
    CHECK(put_file("/r/a", "A") == 0 && put_file("/r/b", "B") == 0);
    CHECK(vfs_mkdir("/", S("/r/d")) == 0 && vfs_mkdir("/", S("/r/e")) == 0 && vfs_mkdir("/", S("/r/full")) == 0);
    CHECK(put_file("/r/full/x", "x") == 0);
    CHECK(open_("/", "/r/a", C2O_O_READ, &f) == 0);                 /* stays usable across the rename */
    CHECK(vfs_rename("/", S("/r/a"), S("/r/a2"), 0) == 0);
    CHECK_STR(get_file("/", "/r/a2"), "A");
    CHECK_STR(get_file("/", "/r/a"), "error -5");
    char b[8];
    CHECK(rd(f, b, 8) == 1 && b[0] == 'A');
    vfs_close(f);
    CHECK(vfs_rename("/", S("/r/a2"), S("/r/b"), C2O_RENAME_NOREPLACE) == C2O_EEXIST);
    CHECK(vfs_rename("/", S("/r/a2"), S("/r/b"), 0) == 0);           /* replaces b */
    CHECK_STR(get_file("/", "/r/b"), "A");
    CHECK(vfs_rename("/", S("/r/b"), S("/r/b"), 0) == 0);            /* onto itself: nothing */
    CHECK(vfs_rename("/", S("/r/nope"), S("/r/z"), 0) == C2O_ENOENT);
    CHECK(vfs_rename("/", S("/r/b"), S("/r/nope/z"), 0) == C2O_ENOENT);
    CHECK(vfs_rename("/", S("/r/b"), S("/r/d"), 0) == C2O_EISDIR);
    CHECK(vfs_rename("/", S("/r/d"), S("/r/b"), 0) == C2O_ENOTDIR);
    CHECK(vfs_rename("/", S("/r/d"), S("/r/full"), 0) == C2O_ENOTEMPTY);
    CHECK(vfs_rename("/", S("/r/d"), S("/r/d/sub"), 0) == C2O_EINVAL);
    CHECK(vfs_mkdir("/", S("/r/d/in")) == 0);
    CHECK(vfs_rename("/", S("/r/d"), S("/r/d/in/deeper"), 0) == C2O_EINVAL);
    CHECK(vfs_rename("/", S("/r/d"), S("/r/e"), 0) == 0);            /* over an empty directory */
    CHECK(type_of("/r/e/in", 0) == C2O_T_DIR && type_of("/r/d", 0) == C2O_ENOENT);
    CHECK(vfs_rename("/", S("/r/e"), S("/r/full/e"), 0) == 0);       /* a whole tree moves */
    CHECK(type_of("/r/full/e/in", 0) == C2O_T_DIR);
    CHECK(vfs_rename("/", S("/r/b"), S("/m2/b"), 0) == C2O_EXDEV);
    CHECK(vfs_rename("/", S("/m2"), S("/r/m2"), 0) == C2O_EBUSY);
    CHECK(vfs_rename("/", S("/r"), S("/m2"), 0) == C2O_EBUSY);
    CHECK(vfs_rename("/", S("/"), S("/r/root"), 0) == C2O_EBUSY);
    CHECK(vfs_rename("/", S("/r/b"), S("/r/b"), 7) == C2O_EINVAL);
    CHECK_STR(list("/r"), "full b");
    rm_rf("/r");
}

/* ---- owners, modes, times, ftruncate, statfs ---- */
static void test_meta(void) {
    struct file *f;
    struct c2o_statx x, y;
    fake_now = 1000;
    CHECK(vfs_mkdir("/", S("/t")) == 0);
    CHECK(vfs_open_mode("/", S("/t/f"), C2O_O_WRITE | C2O_O_CREATE, 0600, &f) == 0);
    CHECK(vfs_open_mode("/", S("/t/g"), C2O_O_WRITE | C2O_O_CREATE, 010000, &f) == C2O_EINVAL);
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0);
    CHECK(x.mode == 0600 && x.uid == 0 && x.gid == 0 && x.nlink == 1 && x.flags == 0);
    CHECK(x.atime_ns == 1000 && x.mtime_ns == 1000 && x.ctime_ns == 1000 && x.btime_ns == 1000);
    CHECK(x.dev == 1 && x.alloc == 0);
    CHECK(vfs_statx("/", S("/t"), 0, &y) == 0 && y.mode == 0755 && y.mtime_ns == 1000);
    fake_now = 2000;
    CHECK(wr(f, "hello", 5) == 5);
    CHECK(vfs_fstatx(f, &x) == 0 && x.mtime_ns == 2000 && x.ctime_ns == 2000 && x.btime_ns == 1000);
    CHECK(x.size == 5 && x.alloc == 4096);
    CHECK(vfs_statx("/", S("/t"), 0, &y) == 0 && y.mtime_ns == 1000);   /* writing a file isn't a dir change */
    /* access time: only when older than the modify time, or a day old */
    fake_now = 3000;
    CHECK_STR(get_file("/", "/t/f"), "hello");
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0 && x.atime_ns == 3000);
    fake_now = 4000;
    CHECK_STR(get_file("/", "/t/f"), "hello");
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0 && x.atime_ns == 3000);
    fake_now = 3000 + 86400ll * 1000000000ll + 1;
    CHECK_STR(get_file("/", "/t/f"), "hello");
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0 && x.atime_ns == fake_now);
    /* setattr */
    fake_now = 5000;
    struct c2o_setattr a = { C2O_SET_MODE | C2O_SET_UID | C2O_SET_GID | C2O_SET_FLAGS, 0751, 1001, 1002,
                             C2O_ATTR_HIDDEN | C2O_ATTR_ARCHIVE, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/t/f"), 0, &a) == 0);
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0);
    CHECK(x.mode == 0751 && x.uid == 1001 && x.gid == 1002 && x.flags == (C2O_ATTR_HIDDEN | C2O_ATTR_ARCHIVE));
    CHECK(x.ctime_ns == 5000 && x.mtime_ns == 2000);
    struct c2o_setattr tm = { C2O_SET_ATIME | C2O_SET_MTIME | C2O_SET_BTIME, 0, 0, 0, 0, 0, -5, 123456789012345ll, 7 };
    CHECK(vfs_fsetattr(f, &tm) == 0);
    CHECK(vfs_fstatx(f, &x) == 0 && x.atime_ns == -5 && x.mtime_ns == 123456789012345ll && x.btime_ns == 7);
    fake_now = 6000;
    struct c2o_setattr nowa = { C2O_SET_ATIME_NOW | C2O_SET_MTIME_NOW, 0, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/t/f"), 0, &nowa) == 0);
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0 && x.atime_ns == 6000 && x.mtime_ns == 6000);
    struct c2o_setattr bad = { 0x200, 0, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/t/f"), 0, &bad) == C2O_EINVAL);
    bad = (struct c2o_setattr){ C2O_SET_MODE, 010000, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/t/f"), 0, &bad) == C2O_EINVAL);
    bad = (struct c2o_setattr){ C2O_SET_FLAGS, 0, 0, 0, 0x20, 0, 0, 0, 0 };
    CHECK(vfs_fsetattr(f, &bad) == C2O_EINVAL);
    bad = (struct c2o_setattr){ C2O_SET_ATIME | C2O_SET_ATIME_NOW, 0, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/t/f"), 0, &bad) == C2O_EINVAL);
    CHECK(vfs_setattr("/", S("/t/f"), 2, &a) == C2O_EINVAL);
    CHECK(vfs_setattr("/", S("/t/nope"), 0, &a) == C2O_ENOENT);
    /* setattr on a link: follows unless NOFOLLOW */
    CHECK(vfs_symlink("/", S("f"), S("/t/l")) == 0);
    struct c2o_setattr m2 = { C2O_SET_MODE, 0444, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/t/l"), C2O_AT_NOFOLLOW, &m2) == 0);
    CHECK(vfs_statx("/", S("/t/l"), C2O_AT_NOFOLLOW, &x) == 0 && x.mode == 0444);
    CHECK(vfs_statx("/", S("/t/f"), 0, &x) == 0 && x.mode == 0751);
    /* ftruncate */
    CHECK(vfs_ftruncate(f, 10000) == 0);
    CHECK(vfs_fstatx(f, &x) == 0 && x.size == 10000 && x.alloc == 4096);
    CHECK(vfs_ftruncate(f, 2) == 0);
    CHECK_STR(get_file("/", "/t/f"), "he");
    CHECK(vfs_ftruncate(f, RAMFS_FILE_MAX + 1) == C2O_ENOSPC);
    CHECK(vfs_ftruncate(f, (uint64_t)INT64_MAX + 1) == C2O_EINVAL);
    vfs_close(f);
    CHECK(open_("/", "/t/f", C2O_O_READ, &f) == 0);
    CHECK(vfs_ftruncate(f, 0) == C2O_EBADF);
    vfs_close(f);
    CHECK(open_("/", "/t", C2O_O_READ, &f) == 0);
    struct c2o_stat st;
    CHECK(vfs_fstat(f, &st) == 0 && st.type == C2O_T_DIR);
    vfs_close(f);
    /* a directory's times move with its entries */
    fake_now = 7000;
    CHECK(put_file("/t/new", "") == 0);
    CHECK(vfs_statx("/", S("/t"), 0, &y) == 0 && y.mtime_ns == 7000 && y.ctime_ns == 7000);
    fake_now = 8000;
    CHECK(vfs_rename("/", S("/t/new"), S("/t/new2"), 0) == 0);
    CHECK(vfs_statx("/", S("/t"), 0, &y) == 0 && y.mtime_ns == 8000);
    CHECK(vfs_statx("/", S("/t/new2"), 0, &x) == 0 && x.ctime_ns == 8000 && x.btime_ns == 7000);
    fake_now = 9000;
    CHECK(vfs_unlink("/", S("/t/new2")) == 0);
    CHECK(vfs_statx("/", S("/t"), 0, &y) == 0 && y.mtime_ns == 9000);
    /* statfs: what the data takes, the root's and a mount's */
    struct c2o_statfs fs, fs2;
    CHECK(vfs_statfs("/", S("/t"), &fs) == 0);
    CHECK(fs.kind == C2O_FSK_RAM && fs.block_size == 4096 && fs.name_max == 255 && fs.flags == 0 && fs.dev == 1);
    CHECK(fs.total_bytes == pmm_total_pages() / 2 * 4096 && fs.free_bytes <= fs.total_bytes && fs.files >= 3);
    uint64_t pages_before = ramfs_data_pages();
    CHECK(put_file("/t/big", "x") == 0);                            /* one data page: small files need no tree */
    CHECK(ramfs_data_pages() == pages_before + 1);
    CHECK(vfs_statfs("/", S("/t/big"), &fs2) == 0 && fs2.free_bytes <= fs.free_bytes - 4096 && fs2.files == fs.files + 1);
    /* 64 KiB still without a tree; one page more starts it */
    struct file *bf;
    static uint8_t blk[65536 + 4096];
    CHECK(open_("/", "/t/big", C2O_O_WRITE | C2O_O_TRUNC, &bf) == 0);
    CHECK(wr(bf, blk, 65536) == 65536 && ramfs_data_pages() == pages_before + 16);
    CHECK(wr(bf, blk, 4096) == 4096 && ramfs_data_pages() == pages_before + 18);
    CHECK(vfs_ftruncate(bf, 3) == 0 && ramfs_data_pages() == pages_before + 1);
    vfs_close(bf);
    CHECK(vfs_statfs("/", S("/m2"), &fs2) == 0 && fs2.dev == 2 && fs2.files == 1);
    CHECK(vfs_statfs("/", S("/nope"), &fs2) == C2O_ENOENT);
    rm_rf("/t");
}

/* ---- case-insensitive, case-preserving ---- */
static void test_fold(void) {
    struct file *f;
    struct c2o_statfs fs;
    CHECK(vfs_statfs("/", S("/ci"), &fs) == 0 && fs.flags == C2O_FS_FOLD);
    CHECK(put_file("/ci/Readme.TXT", "r") == 0);
    CHECK_STR(get_file("/", "/ci/README.txt"), "r");
    CHECK_STR(get_file("/", "/ci/readme.txt"), "r");
    CHECK(open_("/", "/ci/readme.TXT", C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL, &f) == C2O_EEXIST);
    CHECK(put_file("/ci/readme.txt", "R2") == 0);                   /* the same file */
    CHECK_STR(list("/ci"), "Readme.TXT");                           /* its first spelling kept */
    CHECK(vfs_mkdir("/", S("/ci/Dir")) == 0);
    CHECK(vfs_mkdir("/", S("/ci/DIR")) == C2O_EEXIST);
    CHECK(put_file("/ci/dir/Inner", "i") == 0);
    CHECK_STR(get_file("/ci/DIR", "INNER"), "i");
    char b[C2O_PATH_MAX];
    CHECK(vfs_resolve_dir("/", S("/ci/dIr"), b) == 0);
    CHECK_STR(b, "/ci/dIr");                                         /* the cwd keeps the caller's spelling */
    /* a case-only rename changes the stored name */
    CHECK(vfs_rename("/", S("/ci/readme.txt"), S("/ci/README.TXT"), 0) == 0);
    CHECK_STR(list("/ci"), "README.TXT Dir");
    CHECK(vfs_rename("/", S("/ci/readme.txt"), S("/ci/Other"), C2O_RENAME_NOREPLACE) == 0);
    CHECK_STR(list("/ci"), "Dir Other");
    CHECK(put_file("/ci/x", "") == 0);
    CHECK(vfs_rename("/", S("/ci/X"), S("/ci/OTHER"), C2O_RENAME_NOREPLACE) == C2O_EEXIST);
    CHECK(vfs_rename("/", S("/ci/X"), S("/ci/OTHER"), 0) == 0);      /* replaces it */
    CHECK_STR(list("/ci"), "Dir OTHER");
    /* the fold rule's edges */
    CHECK(put_file("/ci/\xc4\xb1", "dotless") == 0);                /* ı */
    CHECK_STR(get_file("/", "/ci/i"), "dotless");                   /* ı and i both fold to I */
    CHECK(put_file("/ci/stra\xc3\x9f" "e", "sz") == 0);             /* straße */
    CHECK_STR(get_file("/", "/ci/STRASSE"), "error -5");            /* ß is not SS */
    CHECK_STR(get_file("/", "/ci/STRA\xc3\x9f" "E"), "sz");
    CHECK(put_file("/ci/\xe2\x84\xaa", "kelvin") == 0);             /* the Kelvin sign */
    CHECK(put_file("/ci/k", "k") == 0);                             /* a different name */
    CHECK_STR(get_file("/", "/ci/K"), "k");
    CHECK(put_file("/ci/\xf0\x90\x90\xa8", "deseret") == 0);       /* above the BMP: no folding */
    CHECK(put_file("/ci/\xf0\x90\x90\x80", "DESERET") == 0);
    CHECK_STR(get_file("/", "/ci/\xf0\x90\x90\xa8"), "deseret");
    CHECK(put_file("/ci/\xed\xa0\x80" "a", "lone") == 0);           /* a lone surrogate: WTF-8 */
    CHECK_STR(get_file("/", "/ci/\xed\xa0\x80" "A"), "lone");
    CHECK(put_file("/ci/bad\xff", "x") == C2O_EILSEQ);
    CHECK(put_file("/ci/\xed\xa0\x80\xed\xb0\x80", "x") == C2O_EILSEQ);   /* a pair as two 3-byte sequences */
    CHECK(vfs_mkdir("/", S("/ci/bad\xc0\x80")) == C2O_EILSEQ);
    CHECK(vfs_unlink("/", S("/ci/I")) == 0);                       /* removes ı by another spelling */
    CHECK_STR(get_file("/", "/ci/\xc4\xb1"), "error -5");
    /* a long name whose folded form is longer than 255 bytes */
    char nm[260];
    int k = 0;
    nm[k++] = '/'; nm[k++] = 'c'; nm[k++] = 'i'; nm[k++] = '/';
    for (int i = 0; i < 127; i++) { nm[k++] = (char)0xc9; nm[k++] = (char)0x90; }   /* ɐ x 127 = 254 bytes */
    nm[k] = 0;
    CHECK(put_file(nm, "grow") == 0);                               /* its key is 381 bytes */
    CHECK_STR(get_file("/", nm), "grow");
    CHECK(vfs_unlink("/", S(nm)) == 0);
    /* the plain root stays case-sensitive */
    CHECK(put_file("/Aa", "1") == 0 && put_file("/aa", "2") == 0);
    CHECK_STR(get_file("/", "/AA"), "error -5");
    CHECK(vfs_unlink("/", S("/Aa")) == 0 && vfs_unlink("/", S("/aa")) == 0);
    CHECK(put_file("/bad\xff", "bytes") == 0);                      /* any bytes outside a folding mount */
    CHECK(vfs_unlink("/", S("/bad\xff")) == 0);
    rm_rf("/ci/Dir");
    struct file *d;
    CHECK(open_("/", "/ci", C2O_O_READ, &d) == 0);
    struct c2o_dirent e;
    char names[16][C2O_NAME_MAX + 1];
    int n = 0;
    while (n < 16 && vfs_readdir(d, &e) == 1) strcpy(names[n++], e.name);
    vfs_close(d);
    for (int i = 0; i < n; i++) {
        char p[C2O_NAME_MAX + 8];
        snprintf(p, sizeof p, "/ci/%s", names[i]);
        CHECK(vfs_unlink("/", S(p)) == 0);
    }
    CHECK_STR(list("/ci"), "");
}

/* ---- overlays ---- */
static const char DARWIN_KEY[] = "darwin", OTHER_KEY[] = "other";

static void test_overlay(void) {
    struct file *f;
    CHECK(vfs_mkdir("/", S("/usr")) == 0 && vfs_mkdir("/", S("/usr/lib")) == 0);
    CHECK(put_file("/usr/lib/real.txt", "real") == 0 && put_file("/usr/lib/both.txt", "real-both") == 0);
    CHECK(vfs_mkdir("/", S("/usr/lib/realdir")) == 0 && vfs_mkdir("/", S("/usr/lib/sub")) == 0);
    CHECK(put_file("/usr/lib/realdir/under", "under") == 0);
    CHECK(put_file("/usr/lib/sub/r", "r") == 0);
    CHECK(vfs_mkdir("/", S("/pk")) == 0 && vfs_mkdir("/", S("/pk/lib")) == 0 && vfs_mkdir("/", S("/pk/sys")) == 0);
    CHECK(put_file("/pk/lib/pack.dylib", "pack") == 0 && put_file("/pk/lib/both.txt", "pack-both") == 0);
    CHECK(vfs_mkdir("/", S("/pk/lib/sub")) == 0 && put_file("/pk/lib/sub/p", "p") == 0);
    CHECK(put_file("/pk/lib/realdir", "a file hides the real directory") == 0);
    CHECK(vfs_symlink("/", S("/usr/lib/pack.dylib"), S("/pk/lib/alias")) == 0);   /* resolved in the view */
    CHECK(put_file("/pk/sys/core", "core") == 0);
    /* adding */
    CHECK(vfs_overlay_add(DARWIN_KEY, "/usr/lib", "/pk/lib") == 0);
    CHECK(vfs_overlay_add(DARWIN_KEY, "/System", "/pk/sys") == 0);
    CHECK(vfs_overlay_add(DARWIN_KEY, "/usr/lib", "/pk/sys") == C2O_EEXIST);
    CHECK(vfs_overlay_add(DARWIN_KEY, "/usr//x", "/pk") == C2O_EINVAL);
    CHECK(vfs_overlay_add(DARWIN_KEY, "/", "/pk") == C2O_EINVAL);
    CHECK(vfs_overlay_add(DARWIN_KEY, "/a", "/usr/lib/x") == C2O_EINVAL);   /* a target under a prefix */
    CHECK(vfs_overlay_add(0, "/a", "/pk") == C2O_EINVAL);
    /* the native view sees only the real tree */
    cur_view = 0;
    CHECK_STR(get_file("/", "/usr/lib/both.txt"), "real-both");
    CHECK_STR(get_file("/", "/usr/lib/pack.dylib"), "error -5");
    CHECK_STR(list("/usr/lib"), "real.txt both.txt realdir sub");
    /* the Darwin view: the overlay first */
    cur_view = DARWIN_KEY;
    CHECK_STR(get_file("/", "/usr/lib/both.txt"), "pack-both");
    CHECK_STR(get_file("/", "/usr/lib/pack.dylib"), "pack");
    CHECK_STR(get_file("/", "/usr/lib/real.txt"), "real");
    CHECK_STR(get_file("/", "/usr/lib/alias"), "pack");
    CHECK_STR(get_file("/usr", "lib/sub/p"), "p");                  /* merged directories */
    CHECK_STR(get_file("/usr", "lib/sub/r"), "r");
    CHECK_STR(get_file("/", "/usr/lib/realdir"), "a file hides the real directory");
    CHECK_STR(get_file("/", "/usr/lib/realdir/under"), "error -9");   /* hidden for deeper paths too: ENOTDIR */
    CHECK(open_("/", "/usr/lib/realdir", C2O_O_READ, &f) == 0 && f->v->type == C2O_T_FILE && !f->under);   /* it holds nothing of the directory it hides */
    vfs_close(f);
    CHECK_STR(get_file("/", "/System/core"), "core");               /* only in the overlay */
    CHECK_STR(list("/usr/lib"), "pack.dylib both.txt sub realdir alias real.txt");
    CHECK_STR(list("/usr/lib/sub"), "p r");
    CHECK_STR(list("/System"), "core");
    /* the overlay is read-only; new names go to the real tree */
    CHECK(open_("/", "/usr/lib/both.txt", C2O_O_WRITE, &f) == C2O_EROFS);
    CHECK(open_("/", "/usr/lib/both.txt", C2O_O_READ | C2O_O_TRUNC | C2O_O_WRITE, &f) == C2O_EROFS);
    CHECK(vfs_unlink("/", S("/usr/lib/pack.dylib")) == C2O_EROFS);
    CHECK(vfs_rename("/", S("/usr/lib/pack.dylib"), S("/usr/lib/x"), 0) == C2O_EROFS);
    CHECK(vfs_rename("/", S("/usr/lib/real.txt"), S("/usr/lib/both.txt"), 0) == C2O_EROFS);
    struct c2o_setattr a = { C2O_SET_MODE, 0700, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(vfs_setattr("/", S("/usr/lib/pack.dylib"), 0, &a) == C2O_EROFS);
    CHECK(open_("/", "/usr/lib/pack.dylib", C2O_O_READ, &f) == 0);
    CHECK(vfs_fsetattr(f, &a) == C2O_EROFS);
    struct c2o_statx x;
    CHECK(vfs_fstatx(f, &x) == 0 && x.type == C2O_T_FILE && x.size == 4);
    vfs_close(f);
    CHECK(vfs_setattr("/", S("/usr/lib/real.txt"), 0, &a) == 0);
    CHECK(put_file("/usr/lib/new.txt", "new") == 0);
    CHECK(vfs_mkdir("/", S("/System/newdir")) == C2O_EROFS);         /* its directory exists only in the pack */
    CHECK(vfs_mkdir("/", S("/usr/lib/sub")) == C2O_EEXIST);
    CHECK(vfs_unlink("/", S("/usr/lib/real.txt")) == 0);
    struct c2o_statfs fs;
    CHECK(vfs_statfs("/", S("/usr/lib/pack.dylib"), &fs) == 0 && (fs.flags & C2O_FS_RDONLY));
    CHECK(vfs_statfs("/", S("/usr/lib/new.txt"), &fs) == 0 && !(fs.flags & C2O_FS_RDONLY));
    char b[C2O_PATH_MAX];
    CHECK(vfs_resolve_dir("/", S("/usr/lib/sub"), b) == 0);
    CHECK_STR(b, "/usr/lib/sub");                                    /* the view's own path */
    /* another view sees nothing of it */
    cur_view = OTHER_KEY;
    CHECK_STR(get_file("/", "/usr/lib/new.txt"), "new");
    CHECK_STR(get_file("/", "/System/core"), "error -5");
    /* limits and dropping */
    for (int i = 0; i < 6; i++) {
        char p[16];
        snprintf(p, sizeof p, "/o%d", i);
        CHECK(vfs_overlay_add(DARWIN_KEY, p, "/pk") == 0);
    }
    CHECK(vfs_overlay_add(DARWIN_KEY, "/o9", "/pk") == C2O_ENOMEM);  /* 8 per view */
    vfs_overlay_drop(DARWIN_KEY);
    cur_view = DARWIN_KEY;
    CHECK_STR(get_file("/", "/usr/lib/pack.dylib"), "error -5");
    cur_view = 0;
    rm_rf("/usr");
    rm_rf("/pk");
}

/* ---- review fixes: failed writes, trailing slashes, the heap quota ---- */
static void test_edges(void) {
    struct file *f, *g;
    struct c2o_statx x;
    CHECK(vfs_mkdir("/", S("/q")) == 0);
    /* ramfs's own contract (an on-disk file system gets the same rules):
     * create refuses a name that is there, also by another case when folding */
    struct vnode *rr = ramfs_new(), *fr = ramfs_new_flags(RAMFS_FOLD), *na, *nA, *nb, *vx;
    struct vnode_new nf = { C2O_T_FILE, 0644, 0, 0, 0, 0 };
    CHECK(rr->ops->create(rr, "a", 1, &nf, &na) == 0);
    CHECK(rr->ops->create(rr, "a", 1, &nf, &vx) == C2O_EEXIST);
    CHECK(rr->ops->create(rr, "A", 1, &nf, &nA) == 0);             /* another name without folding */
    CHECK(fr->ops->create(fr, "Ab", 2, &nf, &nb) == 0);
    CHECK(fr->ops->create(fr, "aB", 2, &nf, &vx) == C2O_EEXIST);
    struct c2o_setattr wide = { C2O_SET_MODE, 0177777, 0, 0, 0, 0, 0, 0, 0 };   /* the file system masks too */
    struct c2o_statx sx;
    CHECK(na->ops->setattr(na, &wide) == 0);
    na->ops->statx(na, &sx);
    CHECK(sx.mode == 07777);
    vnode_put(na);
    vnode_put(nA);
    vnode_put(nb);
    CHECK(rr->ops->remove(rr, "a", 1) == 0 && rr->ops->remove(rr, "A", 1) == 0);
    CHECK(fr->ops->remove(fr, "AB", 2) == 0);
    ramfs_free_empty(rr);
    ramfs_free_empty(fr);
    /* a write that stores nothing doesn't move the size: fill the quota,
     * then write far out */
    static uint8_t chunk[65536];
    CHECK(open_("/", "/q/far", C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE, &g) == 0);
    CHECK(open_("/", "/q/fill", C2O_O_WRITE | C2O_O_CREATE, &f) == 0);
    while (wr(f, chunk, sizeof chunk) > 0) {}
    CHECK(ramfs_data_pages() <= pmm_total_pages() / 2);           /* data and tree pages within the quota */
    struct file *h;
    CHECK(open_("/", "/q/more", C2O_O_WRITE | C2O_O_CREATE, &h) == C2O_ENOSPC);   /* even a node needs room */
    CHECK(vfs_seek(g, 100ll << 30, C2O_SEEK_SET) == (100l << 30));
    CHECK(wr(g, "x", 1) == C2O_ENOSPC);
    CHECK(vfs_fstatx(g, &x) == 0 && x.size == 0);
    vfs_close(g);
    vfs_close(f);
    CHECK(vfs_unlink("/", S("/q/fill")) == 0 && vfs_unlink("/", S("/q/far")) == 0);
    /* truncating into a deep tree keeps what's before the cut; shrinking
     * inside a page and growing again reads zeros */
    static uint8_t pat[1 << 20];
    for (size_t i = 0; i < sizeof pat; i++) pat[i] = (uint8_t)(i * 13 + 7);
    CHECK(open_("/", "/q/deep", C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE, &g) == 0);
    for (int k = 0; k < 5; k++)                                   /* 5 MiB: past 64 KiB + 2 MiB, a 2-level tree */
        for (size_t at = 0; at < sizeof pat;) { long w = wr(g, pat + at, sizeof pat - at); CHECK(w > 0); if (w <= 0) break; at += (size_t)w; }
    CHECK(vfs_ftruncate(g, (1 << 20) + 100) == 0);
    static uint8_t back[1 << 20];
    CHECK(vfs_seek(g, 0, C2O_SEEK_SET) == 0);
    for (size_t at = 0; at < sizeof back;) { long r = rd(g, back + at, sizeof back - at); CHECK(r > 0); if (r <= 0) break; at += (size_t)r; }
    CHECK(!memcmp(back, pat, sizeof pat));
    uint8_t tail[200];
    CHECK(rd(g, tail, sizeof tail) == 100 && !memcmp(tail, pat, 100));
    CHECK(vfs_ftruncate(g, 3) == 0 && vfs_ftruncate(g, 4096) == 0);
    CHECK(vfs_seek(g, 0, C2O_SEEK_SET) == 0 && rd(g, back, 4096) == 4096);
    CHECK(!memcmp(back, pat, 3) && back[3] == 0 && back[100] == 0 && back[4095] == 0);
    vfs_close(g);
    CHECK(vfs_unlink("/", S("/q/deep")) == 0);
    /* a trailing slash means a directory (POSIX): following a link to one */
    CHECK(put_file("/q/file", "f") == 0 && vfs_mkdir("/", S("/q/dir")) == 0);
    CHECK(vfs_symlink("/", S("dir"), S("/q/dl")) == 0 && vfs_symlink("/", S("file"), S("/q/fl")) == 0);
    CHECK(open_("/", "/q/file/", C2O_O_READ, &f) == C2O_ENOTDIR);
    CHECK(open_("/", "/q/new/", C2O_O_WRITE | C2O_O_CREATE, &f) == C2O_EISDIR);
    CHECK(type_of("/q/new", 0) == C2O_ENOENT);
    CHECK(open_("/", "/q/dir/", C2O_O_READ, &f) == 0);
    vfs_close(f);
    CHECK(type_of("/q/dl/", C2O_AT_NOFOLLOW) == C2O_T_DIR);      /* the slash follows the link */
    CHECK(type_of("/q/fl/", 0) == C2O_ENOTDIR);
    CHECK(vfs_unlink("/", S("/q/file/")) == C2O_ENOTDIR);
    CHECK(vfs_unlink("/", S("/q/fl/")) == C2O_ENOTDIR);
    CHECK(vfs_rename("/", S("/q/file/"), S("/q/f2"), 0) == C2O_ENOTDIR);
    CHECK(vfs_mkdir("/", S("/q/d2/")) == 0);                     /* fine for directories */
    CHECK(vfs_rename("/", S("/q/d2/"), S("/q/d3/"), 0) == 0);
    CHECK(vfs_unlink("/", S("/q/d3/")) == 0);
    /* names and link targets count against the quota: 4 KiB targets until
     * ENOSPC, well before the heap runs dry, and all of it comes back */
    uint64_t free0 = pmm_free_pages();
    static char tgt[C2O_PATH_MAX];
    memset(tgt, 't', C2O_PATH_MAX - 1);
    int made = 0, r = 0;
    char p[32];
    for (;;) {
        snprintf(p, sizeof p, "/q/l%d", made);
        if ((r = vfs_symlink("/", tgt, C2O_PATH_MAX - 1, S(p)))) break;
        made++;
    }
    fprintf(stderr, "  links: %d, r %d, free %llu of %llu\n", made, r, (unsigned long long)pmm_free_pages(), (unsigned long long)free0);
    CHECK(r == C2O_ENOSPC && made > 1000 && pmm_free_pages() > free0 / 4);
    struct c2o_statfs fs;
    CHECK(vfs_statfs("/", S("/q"), &fs) == 0 && fs.free_bytes < 2 * 4096 * 4);
    for (int i = 0; i < made; i++) {
        snprintf(p, sizeof p, "/q/l%d", i);
        CHECK(vfs_unlink("/", S(p)) == 0);
    }
    CHECK(pmm_free_pages() == free0);
    rm_rf("/q");
}

/* ---- the model fuzz: rename and random spellings ---- */
#define NP 39
#define MAXF 3000
static char mpath[NP][8];
static int mparent[NP], mtype[NP];
static uint64_t msize[NP];
static uint8_t *mdata[NP];
static const char *pre;                  /* where the tree lives */
static int folding;

static uint64_t rng = 0xfeedfacecafebeefull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void model_init(void) {
    int n = 0;
    for (int d = 1; d <= 3; d++) {
        int count = d == 1 ? 3 : d == 2 ? 9 : 27;
        for (int i = 0; i < count; i++) {
            char comps[3];
            int x = i, k = 0;
            for (int j = d - 1; j >= 0; j--) { comps[j] = (char)('a' + x % 3); x /= 3; }
            for (int j = 0; j < d; j++) { mpath[n][k++] = '/'; mpath[n][k++] = comps[j]; }
            mpath[n][k] = 0;
            mparent[n] = -1;
            for (int q = 0; q < n; q++)
                if (strlen(mpath[q]) == (size_t)k - 2 && !strncmp(mpath[q], mpath[n], (size_t)k - 2)) mparent[n] = q;
            mtype[n] = 0;
            msize[n] = 0;
            mdata[n] = calloc(1, MAXF);
            n++;
        }
    }
}

static int model_reach(int id) {
    int chain[3], n = 0;
    for (int p = mparent[id]; p >= 0; p = mparent[p]) chain[n++] = p;
    for (int i = n - 1; i >= 0; i--) {
        if (!mtype[chain[i]]) return C2O_ENOENT;
        if (mtype[chain[i]] != C2O_T_DIR) return C2O_ENOTDIR;
    }
    return 0;
}

static int model_children(int id) {
    int n = 0;
    for (int i = 0; i < NP; i++) n += mparent[i] == id && mtype[i];
    return n;
}

static int under(int id, int anc) {           /* is anc a proper ancestor of id? */
    for (int p = mparent[id]; p >= 0; p = mparent[p])
        if (p == anc) return 1;
    return 0;
}

/* mpath[id] under pre, letters in random case on a folding mount. */
static void spell(int id, char *out) {
    snprintf(out, 64, "%s%s", pre, mpath[id]);
    if (!folding) return;
    for (char *c = out + strlen(pre); *c; c++)
        if (*c >= 'a' && *c <= 'z' && next() % 2) *c = (char)(*c - 32);
}

static void fuzz(int rounds) {
    static uint8_t buf[MAXF + 100];
    for (int round = 0; round < rounds; round++) {
        int id = (int)(next() % NP), want, got;
        char p[64], q[64];
        spell(id, p);
        int reach = model_reach(id);
        struct file *f;
        switch (next() % 6) {
        case 0:
            want = reach ? reach : mtype[id] ? C2O_EEXIST : 0;
            got = vfs_mkdir("/", S(p));
            CHECK(got == want);
            if (!got) mtype[id] = C2O_T_DIR, msize[id] = 0;
            break;
        case 1: {
            want = reach ? reach : mtype[id] == C2O_T_DIR ? C2O_EISDIR : 0;
            got = vfs_open("/", S(p), C2O_O_WRITE | C2O_O_CREATE, &f);
            CHECK(got == want);
            if (got) break;
            if (!mtype[id]) mtype[id] = C2O_T_FILE, msize[id] = 0;
            uint64_t off = next() % (MAXF / 2), len = next() % (MAXF / 2);
            for (uint64_t i = 0; i < len; i++) buf[i] = (uint8_t)next();
            CHECK(vfs_seek(f, (int64_t)off, C2O_SEEK_SET) == (long)off && wr(f, buf, len) == (long)len);
            memcpy(mdata[id] + off, buf, len);
            if (off + len > msize[id]) msize[id] = off + len;
            vfs_close(f);
            break;
        }
        case 2:
            want = reach ? reach : !mtype[id] ? C2O_ENOENT : 0;
            got = vfs_open("/", S(p), C2O_O_READ, &f);
            CHECK(got == want);
            if (got) break;
            if (mtype[id] == C2O_T_FILE) {
                long n = rd(f, buf, sizeof buf);
                CHECK(n == (long)msize[id] && !memcmp(buf, mdata[id], (size_t)(n > 0 ? n : 0)));
            } else {
                struct c2o_dirent e;
                int n = 0;
                while (vfs_readdir(f, &e) == 1) n++;
                CHECK(n == model_children(id));
            }
            vfs_close(f);
            break;
        case 3:
            want = reach ? reach : !mtype[id] ? C2O_ENOENT : (mtype[id] == C2O_T_DIR && model_children(id)) ? C2O_ENOTEMPTY : 0;
            got = vfs_unlink("/", S(p));
            CHECK(got == want);
            if (!got) mtype[id] = 0, msize[id] = 0, memset(mdata[id], 0, MAXF);
            break;
        default: {                                    /* rename id -> to (never a non-empty directory) */
            int to = (int)(next() % NP), reach2 = model_reach(to);
            unsigned fl = next() % 4 == 0 ? C2O_RENAME_NOREPLACE : 0;
            if (mtype[id] == C2O_T_DIR && model_children(id)) break;
            spell(to, q);
            if (reach) want = reach;
            else if (reach2) want = reach2;
            else if (!mtype[id]) want = C2O_ENOENT;
            else if (to == id) want = 0;
            else if (mtype[to] && (fl & C2O_RENAME_NOREPLACE)) want = C2O_EEXIST;
            else if (mtype[id] == C2O_T_DIR && under(to, id)) want = C2O_EINVAL;
            else if (mtype[to] && mtype[id] == C2O_T_DIR && mtype[to] != C2O_T_DIR) want = C2O_ENOTDIR;
            else if (mtype[to] && mtype[id] != C2O_T_DIR && mtype[to] == C2O_T_DIR) want = C2O_EISDIR;
            else if (mtype[to] == C2O_T_DIR && model_children(to)) want = C2O_ENOTEMPTY;
            else want = 0;
            got = vfs_rename("/", S(p), S(q), fl);
            CHECK(got == want);
            if (!got && to != id) {
                mtype[to] = mtype[id];
                msize[to] = msize[id];
                memcpy(mdata[to], mdata[id], MAXF);
                mtype[id] = 0;
                msize[id] = 0;
                memset(mdata[id], 0, MAXF);
            }
            if (got != want) fprintf(stderr, "  rename %s -> %s: got %d want %d\n", p, q, got, want);
        }
        }
        CHECK(lock_depth == 0);
        if (check_failures > 20) {
            fprintf(stderr, "  stopping fuzz: round %d, path %s\n", round, p);
            return;
        }
    }
}

static void fuzz_run(const char *where, int fold, int rounds) {
    pre = where;
    folding = fold;
    model_init();
    fuzz(rounds);
    int files = 0, dirs = 0;
    for (int i = 0; i < NP; i++) { files += mtype[i] == C2O_T_FILE; dirs += mtype[i] == C2O_T_DIR; }
    printf("vfs-k10 fuzz on %s: %d operations, %d files and %d directories at the end\n", where, rounds, files, dirs);
    for (int i = NP - 1; i >= 0; i--) {
        if (mtype[i]) {
            char p[64];
            snprintf(p, sizeof p, "%s%s", pre, mpath[i]);
            CHECK(vfs_unlink("/", S(p)) == 0);
        }
        free(mdata[i]);
    }
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 64 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 64 * MiB } };
    CHECK(pmm_init(ram, 1, 0, 0, 0, ~0ull) == 0);
    uint64_t free0 = pmm_free_pages();

    struct vnode *root = ramfs_new(), *m2 = ramfs_new(), *ci = ramfs_new_flags(RAMFS_FOLD);
    CHECK(root && m2 && ci);
    CHECK(vfs_mount("/", root) == 0);
    CHECK(vfs_mkdir("/", S("/m2")) == 0 && vfs_mount("/m2", m2) == 0);
    CHECK(vfs_mkdir("/", S("/ci")) == 0 && vfs_mount("/ci", ci) == 0);
    CHECK(vfs_mkdir("/", S("/fz")) == 0);
    uint64_t after_mounts = pmm_free_pages();

    test_limits();
    test_links();
    test_rename();
    test_meta();
    test_fold();
    test_overlay();
    test_edges();
    CHECK(lock_depth == 0);
    CHECK(ramfs_data_pages() == 0);
    CHECK(pmm_free_pages() == after_mounts);

    fuzz_run("/fz", 0, 100000);
    fuzz_run("/ci", 1, 100000);
    CHECK(ramfs_data_pages() == 0);
    CHECK(pmm_free_pages() == after_mounts);
    CHECK(free0 - pmm_free_pages() <= 3);
    free(arena);
    CHECK_DONE("vfs-k10");
}
