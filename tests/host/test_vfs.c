/* Host tests for the VFS (kernel/fs/vfs.c), the RAM file system
 * (kernel/fs/ramfs.c) and initfs unpacking, on the real kernel heap and
 * page allocator over a malloc'd arena. Directed tests first, then a
 * fuzzer that runs random operations through random spellings of the same
 * paths and compares every result with a simple model. Run under
 * ASan/UBSan. Our own code. */
#include "check.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "initfs.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "pmm.h"
#include "vfs.h"

#define MiB (1024ull * 1024)

void panic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    abort();
}

/* The lock must be held around file system code and released after. */
static int lock_depth, max_depth;
void kmutex_lock(struct kmutex *m) {
    CHECK(!m->locked);
    m->locked = 1;
    if (++lock_depth > max_depth) max_depth = lock_depth;
}
void kmutex_unlock(struct kmutex *m) { CHECK(m->locked); m->locked = 0; lock_depth--; }
int kmutex_held(const struct kmutex *m) { return m->locked; }

/* K10: the view (no overlays here) and the time. */
const void *vfs_view(void) { return 0; }
const struct cred *vfs_cred(void) { return 0; }
static int64_t fake_now = 1000000000ll * 1700000000ll;
int64_t clock_file_ns(void) { return fake_now; }

/* The part of an archive that is done with is gone. */
static uint8_t *passed_from;
static void passed(const void *upto) {
    CHECK((const uint8_t *)upto > passed_from);
    while (passed_from < (const uint8_t *)upto) *passed_from++ = 0xee;
}

/* ---- a tiny device file system: one directory with "zero" ---- */
static int dev_reads;
static long dev_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v; (void)off;
    CHECK(lock_depth == 0);                 /* devices run unlocked */
    dev_reads++;
    return io_zero(io, 0, n) ? C2O_EFAULT : (long)n;
}
static long dev_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v; (void)off; (void)io;
    CHECK(lock_depth == 0);
    return (long)n;
}
static void dev_stat(struct vnode *v, struct c2o_stat *st) { st->type = (uint32_t)v->type; st->nlink = 1; st->ino = 99; }
static const struct vnode_ops dev_ops = { .flags = VOPS_UNLOCKED_IO, .read = dev_read, .write = dev_write, .stat = dev_stat };
static struct vnode dev_zero = { &dev_ops, 1, C2O_T_DEV, 0 };
static int dd_lookup(struct vnode *d, const char *name, size_t len, struct vnode **out) {
    (void)d;
    if (len != 4 || memcmp(name, "zero", 4)) return C2O_ENOENT;
    vnode_get(&dev_zero);
    *out = &dev_zero;
    return 0;
}
static int dd_readdir(struct vnode *d, uint64_t i, struct c2o_dirent *e) {
    (void)d;
    if (i) return 0;
    e->type = C2O_T_DEV;
    e->name_len = 4;
    memcpy(e->name, "zero", 5);
    return 1;
}
static void dd_stat(struct vnode *v, struct c2o_stat *st) { st->type = (uint32_t)v->type; st->nlink = 1; st->ino = 98; }
static const struct vnode_ops dd_ops = { .lookup = dd_lookup, .readdir = dd_readdir, .stat = dd_stat };
static struct vnode dev_dir = { &dd_ops, 1, C2O_T_DIR, 0 };

/* ---- helpers ---- */
#define S(p) (p), strlen(p)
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
    static char buf[70000];
    struct file *f;
    int r = open_(cwd, p, C2O_O_READ, &f);
    if (r) { snprintf(buf, sizeof buf, "error %d", r); return buf; }
    long n = rd(f, buf, sizeof buf - 1);
    vfs_close(f);
    buf[n < 0 ? 0 : n] = 0;
    return buf;
}

static int count_dir(const char *p) {
    struct file *f;
    if (open_("/", p, C2O_O_READ, &f)) return -1;
    struct c2o_dirent e;
    int n = 0;
    while (vfs_readdir(f, &e) == 1) n++;
    vfs_close(f);
    return n;
}

/* Remove everything under (and including) a directory. */
static void rm_rf(const char *p) {
    struct file *f;
    if (open_("/", p, C2O_O_READ, &f)) return;
    struct c2o_dirent e;
    char (*names)[C2O_NAME_MAX + 1] = malloc(64 * sizeof *names);   /* recursive: not static */
    int types[64], n = 0;
    while (n < 64 && vfs_readdir(f, &e) == 1) { strcpy(names[n], e.name); types[n++] = (int)e.type; }
    vfs_close(f);
    for (int i = 0; i < n; i++) {
        char sub[C2O_PATH_MAX];
        snprintf(sub, sizeof sub, "%s/%s", strcmp(p, "/") ? p : "", names[i]);
        if (types[i] == C2O_T_DIR) rm_rf(sub);
        else { int ur = vfs_unlink("/", S(sub)); if (ur) fprintf(stderr, "  rm %s: %d\n", sub, ur); CHECK(ur == 0); }
    }
    free(names);
    if (strcmp(p, "/")) { int ur = vfs_unlink("/", S(p)); if (ur) fprintf(stderr, "  rmdir %s: %d\n", p, ur); CHECK(ur == 0); }
}

/* ---- the model for the fuzzer: 39 paths, a/b/c up to depth 3 ---- */
#define NP 39
#define MAXF 20000
static char mpath[NP][8];
static int mparent[NP];
static int mtype[NP];
static uint64_t msize[NP];
static uint8_t *mdata[NP];

static void model_init(void) {
    int n = 0;
    for (int d = 1; d <= 3; d++) {
        int count = d == 1 ? 3 : d == 2 ? 9 : 27;
        for (int i = 0; i < count; i++) {
            char s[8];
            int k = 0, x = i;
            char comps[3];
            for (int j = d - 1; j >= 0; j--) { comps[j] = (char)('a' + x % 3); x /= 3; }
            for (int j = 0; j < d; j++) { s[k++] = '/'; s[k++] = comps[j]; }
            s[k] = 0;
            strcpy(mpath[n], s);
            mparent[n] = -1;
            for (int q = 0; q < n; q++)
                if (strlen(mpath[q]) == (size_t)k - 2 && !strncmp(mpath[q], s, (size_t)k - 2)) mparent[n] = q;
            mdata[n] = calloc(1, MAXF);
            n++;
        }
    }
}

/* What walking to the parent of id must give: 0, ENOENT or ENOTDIR. */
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

static uint64_t rng = 0x123456789abcdefull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* A random spelling of mpath[id], and the cwd it's relative to. */
static void spell(int id, char *cwd, char *out) {
    const char *p = mpath[id];
    strcpy(cwd, "/");
    switch (next() % 5) {
    case 0: strcpy(out, p); break;                                   /* /a/b */
    case 1: strcpy(out, p + 1); break;                               /* a/b from / */
    case 2: snprintf(out, 64, "/.//%s/.", p + 1); break;             /* /.//a/b/. (K10: a bare trailing
                                                                        slash means "a directory") */
    case 3: snprintf(out, 64, "../x/..%s", p); break;                /* ../x/../a/b */
    default:                                                         /* from the parent */
        if (mparent[id] >= 0) { strcpy(cwd, mpath[mparent[id]]); strcpy(out, p + strlen(cwd) + 1); }
        else strcpy(out, p);
    }
}

static void fuzz(int rounds) {
    static uint8_t buf[MAXF + 100];
    for (int round = 0; round < rounds; round++) {
        int id = (int)(next() % NP), want, got;
        char cwd[C2O_PATH_MAX], p[80];
        spell(id, cwd, p);
        int reach = model_reach(id);
        struct file *f;
        switch (next() % 7) {
        case 0:                                                      /* mkdir */
            want = reach ? reach : mtype[id] ? C2O_EEXIST : 0;
            got = vfs_mkdir(cwd, S(p));
            CHECK(got == want);
            if (!got) mtype[id] = C2O_T_DIR, msize[id] = 0;
            break;
        case 1: case 2: {                                            /* write somewhere */
            unsigned fl = C2O_O_WRITE | C2O_O_CREATE | (next() % 4 == 0 ? C2O_O_TRUNC : 0);
            want = reach ? reach : mtype[id] == C2O_T_DIR ? C2O_EISDIR : 0;
            got = vfs_open(cwd, S(p), fl, &f);
            CHECK(got == want);
            if (got) break;
            if (!mtype[id]) mtype[id] = C2O_T_FILE, msize[id] = 0;
            if (fl & C2O_O_TRUNC) { memset(mdata[id], 0, MAXF); msize[id] = 0; }
            uint64_t off = next() % (MAXF / 2), len = next() % (MAXF / 2);
            for (uint64_t i = 0; i < len; i++) buf[i] = (uint8_t)next();
            CHECK(vfs_seek(f, (int64_t)off, C2O_SEEK_SET) == (long)off);
            CHECK(wr(f, buf, len) == (long)len);
            memcpy(mdata[id] + off, buf, len);
            if (off + len > msize[id]) msize[id] = off + len;
            vfs_close(f);
            break;
        }
        case 3:                                                      /* read it all */
            want = reach ? reach : !mtype[id] ? C2O_ENOENT : 0;
            got = vfs_open(cwd, S(p), C2O_O_READ, &f);
            CHECK(got == want);
            if (got) break;
            if (mtype[id] == C2O_T_FILE) {
                long n = rd(f, buf, sizeof buf);
                CHECK(n == (long)msize[id]);
                CHECK(n < 0 || !memcmp(buf, mdata[id], (size_t)n));
                CHECK(rd(f, buf, 10) == 0);
            } else {
                CHECK(rd(f, buf, 10) == C2O_EISDIR);
                struct c2o_dirent e;
                int n = 0;
                while (vfs_readdir(f, &e) == 1) n++;
                CHECK(n == model_children(id));
            }
            vfs_close(f);
            break;
        case 4: {                                                    /* stat */
            struct c2o_stat st;
            want = reach ? reach : !mtype[id] ? C2O_ENOENT : 0;
            got = vfs_stat(cwd, S(p), &st);
            CHECK(got == want);
            if (!got) CHECK(st.type == (uint32_t)mtype[id] && st.size == msize[id] && st.nlink == 1);
            break;
        }
        case 5:                                                      /* unlink */
            want = reach ? reach : !mtype[id] ? C2O_ENOENT : (mtype[id] == C2O_T_DIR && model_children(id)) ? C2O_ENOTEMPTY : 0;
            got = vfs_unlink(cwd, S(p));
            CHECK(got == want);
            if (!got) { mtype[id] = 0; msize[id] = 0; memset(mdata[id], 0, MAXF); }
            break;
        default: {                                                   /* resolve as a directory */
            char out[C2O_PATH_MAX];
            want = reach ? reach : !mtype[id] ? C2O_ENOENT : mtype[id] != C2O_T_DIR ? C2O_ENOTDIR : 0;
            got = vfs_resolve_dir(cwd, S(p), out);
            CHECK(got == want);
            if (!got) CHECK_STR(out, mpath[id]);
        }
        }
        CHECK(lock_depth == 0);
        if (check_failures > 20) {
            fprintf(stderr, "  stopping fuzz: round %d, path %s as %s from %s\n", round, mpath[id], p, cwd);
            return;
        }
    }
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 64 * MiB);
    uint64_t A = (uint64_t)(uintptr_t)arena;
    struct mem_range ram[] = { { A, 64 * MiB } };
    CHECK(pmm_init(ram, 1, 0, 0, 0, ~0ull) == 0);
    uint64_t free0 = pmm_free_pages();

    /* --- mounts --- */
    struct file *f, *g;
    CHECK(open_("/", "/x", C2O_O_READ, &f) == C2O_ENOENT);   /* nothing mounted */
    CHECK(vfs_mount("/dev", &dev_dir) == C2O_ENOENT);          /* "/" comes first */
    struct vnode *root = ramfs_new();
    CHECK(root != 0);
    CHECK(vfs_mount("/", root) == 0);
    CHECK(vfs_mount("/dev", &dev_dir) == C2O_ENOENT);          /* no such directory */
    CHECK(vfs_mkdir("/", S("dev")) == 0);
    CHECK(put_file("/notdir", "x") == 0);
    CHECK(vfs_mount("/notdir", &dev_dir) == C2O_ENOTDIR);
    CHECK(vfs_mount("/dev", &dev_dir) == 0);
    CHECK(vfs_mount("/dev", &dev_dir) == C2O_EBUSY);
    CHECK(vfs_unlink("/", S("notdir")) == 0);
    struct c2o_stat st;
    CHECK(vfs_stat("/", S("/dev"), &st) == 0 && st.ino == 98);  /* the mounted root, not the covered dir */
    CHECK(vfs_stat("/", S("/dev/zero"), &st) == 0 && st.type == C2O_T_DEV);
    CHECK(vfs_stat("/dev", S("zero"), &st) == 0 && st.ino == 99);
    CHECK(vfs_stat("/dev", S("../dev/./zero"), &st) == 0 && st.ino == 99);
    CHECK(vfs_unlink("/", S("/dev")) == C2O_EBUSY);
    CHECK(vfs_unlink("/", S("/")) == C2O_EBUSY);
    CHECK(vfs_unlink("/", S("/dev/zero")) == C2O_EROFS);
    /* K10: rename never hands one file system another's vnode */
    CHECK(put_file("/xf", "x") == 0);
    CHECK(vfs_rename("/", S("/xf"), S("/dev/xf"), 0) == C2O_EXDEV);
    CHECK(vfs_rename("/", S("/dev/zero"), S("/zero"), 0) == C2O_EXDEV);
    CHECK(vfs_unlink("/", S("/xf")) == 0);
    CHECK(vfs_mkdir("/", S("/dev/new")) == C2O_EROFS);
    CHECK(open_("/", "/dev/new", C2O_O_WRITE | C2O_O_CREATE, &f) == C2O_EROFS);
    CHECK(vfs_mkdir("/", S("/dev")) == C2O_EEXIST);
    CHECK(vfs_mkdir("/", S("/")) == C2O_EEXIST);
    CHECK(count_dir("/dev") == 1);

    /* --- devices: no lock held, no offset, no seeking --- */
    CHECK(open_("/", "/dev/zero", C2O_O_READ | C2O_O_WRITE, &f) == 0);
    char b[100];
    memset(b, 7, sizeof b);
    CHECK(rd(f, b, 50) == 50 && b[0] == 0 && b[49] == 0 && b[50] == 7);
    CHECK(wr(f, b, 10) == 10);
    CHECK(vfs_seek(f, 0, C2O_SEEK_SET) == C2O_EINVAL);
    CHECK(dev_reads == 1);
    vfs_close(f);
    CHECK(dev_zero.refs == 1);

    /* --- files --- */
    CHECK(open_("/", "/f", C2O_O_READ, &f) == C2O_ENOENT);
    CHECK(open_("/", "/f", C2O_O_CREATE, &f) == C2O_EINVAL);   /* neither read nor write */
    CHECK(open_("/", "/f", C2O_O_READ | C2O_O_TRUNC, &f) == C2O_EINVAL);
    CHECK(open_("/", "/f", C2O_O_READ | C2O_O_EXCL, &f) == C2O_EINVAL);
    CHECK(open_("/", "/f", C2O_O_READ | 0x100, &f) == C2O_EINVAL);
    CHECK(open_("/", "/f", C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL, &f) == 0);
    CHECK(open_("/", "/f", C2O_O_READ | C2O_O_CREATE | C2O_O_EXCL, &g) == C2O_EEXIST);
    CHECK(wr(f, "hello world", 11) == 11);
    CHECK(vfs_seek(f, 0, C2O_SEEK_CUR) == 11);
    CHECK(vfs_seek(f, -5, C2O_SEEK_END) == 6);
    CHECK(rd(f, b, 100) == 5 && !memcmp(b, "world", 5));
    CHECK(rd(f, b, 100) == 0);
    CHECK(vfs_seek(f, -12, C2O_SEEK_END) == C2O_EINVAL);
    CHECK(vfs_seek(f, 0, 3) == C2O_EINVAL);
    CHECK(vfs_seek(f, INT64_MAX, C2O_SEEK_END) == C2O_EINVAL);
    CHECK(vfs_seek(f, 10000, C2O_SEEK_SET) == 10000);          /* a hole */
    CHECK(wr(f, "end", 3) == 3);
    CHECK(vfs_fstat(f, &st) == 0 && st.size == 10003 && st.type == C2O_T_FILE);
    CHECK(vfs_seek(f, 9990, C2O_SEEK_SET) == 9990);
    CHECK(rd(f, b, 100) == 13 && b[0] == 0 && b[9] == 0 && !memcmp(b + 10, "end", 3));
    CHECK(vfs_readdir(f, (struct c2o_dirent *)b) == C2O_ENOTDIR);
    vfs_close(f);
    CHECK_STR(get_file("/", "f"), "hello world");               /* stops at the hole's zeros */

    /* read-only and write-only */
    CHECK(open_("/", "/f", C2O_O_READ, &f) == 0);
    CHECK(wr(f, "x", 1) == C2O_EBADF);
    vfs_close(f);
    CHECK(open_("/", "/f", C2O_O_WRITE, &f) == 0);
    CHECK(rd(f, b, 1) == C2O_EBADF);
    vfs_close(f);
    /* append */
    CHECK(open_("/", "/f", C2O_O_WRITE | C2O_O_TRUNC, &f) == 0);
    CHECK(wr(f, "ab", 2) == 2);
    CHECK(open_("/", "/f", C2O_O_WRITE | C2O_O_APPEND, &g) == 0);
    CHECK(wr(g, "cd", 2) == 2);
    CHECK(wr(f, "XY", 2) == 2);                                  /* f's offset was 2 */
    CHECK(wr(g, "ef", 2) == 2);                                  /* still at the end */
    vfs_close(f);
    vfs_close(g);
    CHECK_STR(get_file("/", "/f"), "abXYef");
    /* truncate keeps the rest zero when growing again */
    CHECK(open_("/", "/f", C2O_O_WRITE | C2O_O_TRUNC, &f) == 0);
    CHECK(vfs_seek(f, 4, C2O_SEEK_SET) == 4 && wr(f, "z", 1) == 1);
    vfs_close(f);
    CHECK(open_("/", "/f", C2O_O_READ, &f) == 0 && rd(f, b, 10) == 5 && !memcmp(b, "\0\0\0\0z", 5));
    vfs_close(f);

    /* directories */
    CHECK(open_("/", "/", C2O_O_WRITE, &f) == C2O_EISDIR);
    CHECK(vfs_mkdir("/", S("d")) == 0);
    CHECK(vfs_mkdir("/", S("d/e")) == 0);
    CHECK(vfs_mkdir("/d", S("e")) == C2O_EEXIST);
    CHECK(vfs_mkdir("/", S("nope/e")) == C2O_ENOENT);
    CHECK(vfs_mkdir("/", S("f/e")) == C2O_ENOTDIR);
    CHECK(open_("/", "f/x", C2O_O_READ, &f) == C2O_ENOTDIR);
    CHECK(put_file("/d/e/file", "deep") == 0);
    CHECK_STR(get_file("/d/e", "../e/file"), "deep");
    CHECK(vfs_unlink("/", S("d")) == C2O_ENOTEMPTY);
    CHECK(vfs_unlink("/", S("d/e/nope")) == C2O_ENOENT);
    char cwd[C2O_PATH_MAX];
    CHECK(vfs_resolve_dir("/", S("d/./e/"), cwd) == 0);
    CHECK_STR(cwd, "/d/e");
    CHECK(vfs_resolve_dir("/", S("f"), cwd) == C2O_ENOTDIR);
    CHECK(vfs_resolve_dir("/", S("nope"), cwd) == C2O_ENOENT);
    CHECK(open_("/", "/d", C2O_O_READ, &f) == 0);
    struct c2o_dirent e;
    CHECK(vfs_readdir(f, &e) == 1 && !strcmp(e.name, "e") && e.type == C2O_T_DIR && e.name_len == 1);
    CHECK(vfs_readdir(f, &e) == 0);
    CHECK(vfs_seek(f, 0, C2O_SEEK_SET) == 0 && vfs_readdir(f, &e) == 1);   /* rewind */
    CHECK(vfs_seek(f, 0, C2O_SEEK_END) == C2O_EINVAL);
    vfs_close(f);
    /* creation order */
    CHECK(put_file("/d/z", "") == 0 && put_file("/d/a", "") == 0 && put_file("/d/m", "") == 0);
    CHECK(open_("/", "/d", C2O_O_READ, &f) == 0);
    const char *order[] = { "e", "z", "a", "m" };
    for (int i = 0; i < 4; i++) CHECK(vfs_readdir(f, &e) == 1 && !strcmp(e.name, order[i]));
    vfs_close(f);
    /* names */
    char longname[C2O_NAME_MAX + 8];
    memset(longname, 'n', sizeof longname);
    longname[C2O_NAME_MAX + 1] = 0;
    CHECK(put_file(longname, "x") == C2O_ENAMETOOLONG);
    longname[C2O_NAME_MAX] = 0;
    CHECK(put_file(longname, "x") == 0);
    CHECK(open_("/", longname, C2O_O_READ, &f) == 0 && vfs_readdir(f, &e) == C2O_ENOTDIR);
    vfs_close(f);
    CHECK(vfs_unlink("/", S(longname)) == 0);
    CHECK(vfs_open("/", "a\0b", 3, C2O_O_READ, &f) == C2O_EINVAL);
    CHECK(vfs_open("/", "", 0, C2O_O_READ, &f) == C2O_EINVAL);

    /* an unlinked file stays readable while open, then goes away */
    CHECK(put_file("/gone", "still here") == 0);
    CHECK(open_("/", "/gone", C2O_O_READ | C2O_O_WRITE, &f) == 0);
    g = vfs_dup(f);
    CHECK(vfs_unlink("/", S("gone")) == 0);
    CHECK(vfs_stat("/", S("gone"), &st) == C2O_ENOENT);
    CHECK(vfs_fstat(f, &st) == 0 && st.nlink == 0 && st.size == 10);
    CHECK(rd(f, b, 100) == 10 && !memcmp(b, "still here", 10));
    CHECK(put_file("/gone", "new") == 0);                       /* a new file, same name */
    CHECK_STR(get_file("/", "gone"), "new");
    vfs_close(f);
    CHECK(wr(g, "more", 4) == 4);                               /* the dup still works */
    vfs_close(g);
    CHECK(vfs_unlink("/", S("gone")) == 0);

    /* big files: many pages, the size cap */
    static uint8_t big[3 * 65536];
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 7 + 3);
    CHECK(open_("/", "/big", C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE, &f) == 0);
    size_t done = 0;
    while (done < sizeof big) {
        long w = wr(f, big + done, sizeof big - done);
        CHECK(w > 0 && w <= C2O_IO_MAX);
        if (w <= 0) break;
        done += (size_t)w;
    }
    CHECK(ramfs_data_pages() >= sizeof big / 4096);
    void *whole;
    size_t wsize;
    CHECK(vfs_read_file("/", S("big"), 1 << 20, &whole, &wsize) == 0);
    CHECK(wsize == sizeof big && !memcmp(whole, big, sizeof big));
    kfree(whole);
    CHECK(vfs_read_file("/", S("big"), 1000, &whole, &wsize) == C2O_E2BIG);
    CHECK(vfs_read_file("/", S("d"), 1000, &whole, &wsize) == C2O_EISDIR);
    CHECK(vfs_read_file("/", S("dev/zero"), 1000, &whole, &wsize) == C2O_EINVAL);
    CHECK(vfs_read_file("/", S("nope"), 1000, &whole, &wsize) == C2O_ENOENT);
    /* K10: sparse up to 512 GiB; a few bytes at the end cost a few pages */
    uint64_t pages0 = ramfs_data_pages();
    CHECK(vfs_seek(f, (int64_t)RAMFS_FILE_MAX - 2, C2O_SEEK_SET) == (long)(RAMFS_FILE_MAX - 2));
    CHECK(wr(f, "abcd", 4) == 2);                               /* up to the cap */
    CHECK(wr(f, "abcd", 4) == C2O_ENOSPC);
    CHECK(ramfs_data_pages() - pages0 <= 5);                    /* one data page, two new top levels, two nodes */
    CHECK(vfs_seek(f, (int64_t)RAMFS_FILE_MAX - 2, C2O_SEEK_SET) == (long)(RAMFS_FILE_MAX - 2));
    CHECK(rd(f, b, 10) == 2 && !memcmp(b, "ab", 2));
    CHECK(vfs_fstat(f, &st) == 0 && st.size == RAMFS_FILE_MAX);
    vfs_close(f);
    CHECK(vfs_unlink("/", S("big")) == 0);

    /* all ramfs data together stops at half of RAM (32 of 64 MiB here) */
    uint64_t data0 = ramfs_data_pages();               /* other files still hold some */
    CHECK(open_("/", "/fill", C2O_O_WRITE | C2O_O_CREATE, &f) == 0);
    uint64_t filled = 0;
    long w;
    while ((w = wr(f, big, 65536)) > 0) filled += (uint64_t)w;
    CHECK(w == C2O_ENOSPC);
    CHECK(filled >= 31 * MiB && filled + data0 * 4096 <= 32 * MiB);
    CHECK(pmm_free_pages() > free0 / 3);          /* the rest is still there */
    vfs_close(f);
    CHECK(vfs_unlink("/", S("fill")) == 0);
    CHECK(ramfs_data_pages() == data0);

    /* descriptor tables */
    struct fdtable t;
    memset(&t, 0, sizeof t);
    CHECK(open_("/", "/f", C2O_O_READ, &f) == 0);
    CHECK(fd_install(&t, f) == 0);
    for (int i = 1; i < C2O_FD_MAX; i++) CHECK(fd_install(&t, vfs_dup(f)) == i);
    g = vfs_dup(f);
    CHECK(fd_install(&t, g) == C2O_EMFILE);
    vfs_close(g);
    CHECK(fd_get(&t, -1) == 0 && fd_get(&t, C2O_FD_MAX) == 0);
    /* K9: fd_get hands out a reference of its own (another thread may close the fd) */
    uint32_t refs0 = f->refs;
    g = fd_get(&t, 5);
    CHECK(g == f && f->refs == refs0 + 1 && lock_depth == 0);
    vfs_close(g);
    CHECK(fd_close(&t, 5) == 0 && fd_close(&t, 5) == C2O_EBADF && fd_get(&t, 5) == 0);
    CHECK(fd_install(&t, vfs_dup(f)) == 5);                    /* lowest free */
    fd_close_all(&t);
    CHECK(fd_get(&t, 0) == 0);

    /* K9: dup2, child maps, two at once (pipes) */
    struct file *a = 0, *b2 = 0;
    CHECK(open_("/", "/f", C2O_O_READ, &a) == 0 && open_("/", "/f", C2O_O_READ, &b2) == 0);
    CHECK(fd_install(&t, a) == 0 && fd_install(&t, b2) == 1);
    CHECK(fd_dup2(&t, 0, 7) == 7 && t.fd[7] == a && a->refs == 2);
    CHECK(fd_dup2(&t, 1, 7) == 7 && t.fd[7] == b2 && a->refs == 1 && b2->refs == 2);   /* 7 closed first */
    CHECK(fd_dup2(&t, 1, 1) == 1 && b2->refs == 2);                                   /* onto itself: nothing */
    CHECK(fd_dup2(&t, 0, -1) == 2 && t.fd[2] == a);                                   /* lowest free */
    CHECK(fd_dup2(&t, 3, 4) == C2O_EBADF && t.fd[4] == 0);
    CHECK(fd_dup2(&t, 0, C2O_FD_MAX) == C2O_EBADF && fd_dup2(&t, 0, -2) == C2O_EBADF);
    CHECK(fd_dup2(&t, -1, 4) == C2O_EBADF && lock_depth == 0);
    struct fdtable c;
    memset(&c, 0, sizeof c);
    int32_t map[4] = { 7, -1, 0, 2 };
    CHECK(fd_copy(&c, &t, map, 4) == 0);
    CHECK(c.fd[0] == b2 && c.fd[1] == 0 && c.fd[2] == a && c.fd[3] == a && a->refs == 4 && b2->refs == 3);
    fd_close_all(&c);
    CHECK(a->refs == 2 && b2->refs == 2);
    int32_t bad[2] = { 0, 9 };                                  /* 9 isn't open: nothing copied */
    CHECK(fd_copy(&c, &t, bad, 2) == C2O_EBADF && c.fd[0] == 0 && a->refs == 2);
    int32_t far[2] = { 0, C2O_FD_MAX };
    CHECK(fd_copy(&c, &t, far, 2) == C2O_EBADF && c.fd[0] == 0);
    CHECK(fd_copy(&c, &t, map, C2O_FD_MAX + 1) == C2O_EINVAL);
    int two[2] = { -9, -9 };
    for (int i = 3; i < C2O_FD_MAX; i++)
        if (i != 7) CHECK(fd_install(&t, vfs_dup(a)) == i);    /* the lowest free each time */
    CHECK(fd_close(&t, 6) == 0);
    /* one slot left (6): a pair doesn't fit and neither is installed */
    CHECK(fd_install2(&t, a, b2, two) == C2O_EMFILE && t.fd[6] == 0 && two[0] == -9);
    fd_close(&t, 5);
    CHECK(fd_install2(&t, a, b2, two) == 0 && two[0] == 5 && two[1] == 6 && t.fd[5] == a && t.fd[6] == b2);
    /* fd_close_file closes fd only while it still holds that file */
    vfs_dup(b2);
    CHECK(fd_close_file(&t, 5, b2) == C2O_EBADF && t.fd[5] == a);
    CHECK(fd_close_file(&t, 6, b2) == 0 && t.fd[6] == 0);
    CHECK(fd_install(&t, b2) == 6);
    /* K11b: n files at once, each with a reference of its own, or none */
    struct fdtable u;
    memset(&u, 0, sizeof u);
    struct file *three[3] = { a, b2, a };
    int got[3];
    uint32_t ra = a->refs, rb = b2->refs;
    CHECK(fd_install_n(&u, three, 3, got) == 0 && got[0] == 0 && got[1] == 1 && got[2] == 2);
    CHECK(u.fd[0] == a && u.fd[1] == b2 && u.fd[2] == a && a->refs == ra + 2 && b2->refs == rb + 1);
    CHECK(fd_install_n(&u, three, 0, got) == 0);
    fd_close_all(&u);
    CHECK(a->refs == ra && b2->refs == rb);
    for (int i = 0; i < C2O_FD_MAX - 2; i++) CHECK(fd_install(&u, vfs_dup(a)) == i);
    CHECK(fd_install_n(&u, three, 3, got) == C2O_EMFILE && b2->refs == rb);      /* two free, three asked: none */
    CHECK(fd_install_n(&u, three, 2, got) == 0 && got[1] == C2O_FD_MAX - 1);
    fd_close_all(&u);
    CHECK(a->refs == ra && b2->refs == rb);
    /* the pair took over the references passed in; keep one each past the close below */
    vfs_dup(a);
    vfs_dup(b2);
    vfs_dup(a);
    vfs_dup(b2);
    fd_close_all(&t);
    CHECK(a->refs == 1 && b2->refs == 1 && lock_depth == 0);
    vfs_close(a);
    vfs_close(b2);

    /* clean up: every page back */
    rm_rf("/d");
    CHECK(vfs_unlink("/", S("f")) == 0);
    CHECK(count_dir("/") == 1);                                 /* dev */
    CHECK(ramfs_data_pages() == 0);

    /* --- initfs unpacking --- */
    {
        static uint8_t img[8 << 20];
        FILE *fp = fopen(INITFS_IMG, "rb");
        size_t n = fp ? fread(img, 1, sizeof img, fp) : 0;
        if (fp) fclose(fp);
        uint64_t bytes;
        static uint8_t whole[sizeof img];
        memcpy(whole, img, n);
        passed_from = img;
        int entries = initfs_unpack(img, n, "/", &bytes, passed);
        CHECK(entries > 10);
        CHECK(passed_from == img + n);          /* all of it was given up, and the files are whole */
        struct initfs_iter it;
        struct initfs_entry e;
        int links = 0;
        CHECK(initfs_open(&it, whole, n) == 0);
        while (initfs_next(&it, &e) == 1) {
            static char name[300];
            static uint8_t got[C2O_IO_MAX];
            struct file *f;
            int l = snprintf(name, sizeof name, "/%.*s", (int)e.name_len, e.name);
            if (e.type == INITFS_LINK) {        /* kept as a link, and it leads to a file */
                long k = vfs_readlink("/", name, (size_t)l, (char *)got, sizeof got);
                CHECK(k == (long)e.size && !memcmp(got, e.data, e.size));
                CHECK(vfs_stat("/", name, (size_t)l, &st) == 0 && st.type == C2O_T_FILE);
                links++;
            }
            if (e.type != INITFS_FILE) continue;
            struct iobuf io = IOBUF_KERNEL(got);
            CHECK(vfs_open("/", name, (size_t)l, C2O_O_READ, &f) == 0);
            uint64_t at = 0;
            for (long k; (k = vfs_read(f, &io, sizeof got)) > 0; at += (uint64_t)k)
                CHECK(at + (uint64_t)k <= e.size && !memcmp(got, e.data + at, (size_t)k));
            CHECK(at == e.size);
            vfs_close(f);
        }
        CHECK(links >= 8);                      /* the short names of /bin/c2o */
        CHECK(vfs_stat("/", S("/bin/sh"), &st) == 0 && st.type == C2O_T_FILE && st.size > 1000);
        CHECK(vfs_stat("/", S("/etc/motd"), &st) == 0);
        CHECK(vfs_stat("/", S("/tmp"), &st) == 0 && st.type == C2O_T_DIR);
        printf("vfs: unpacked %d entries, %llu bytes\n", entries, (unsigned long long)bytes);
        CHECK(initfs_unpack(whole, n - 1, "/", &bytes, 0) < 0);
        CHECK(initfs_unpack(whole, n, "/nope", &bytes, 0) == C2O_ENOENT);
        /* A second entry of a link's name doesn't write through the link, and a
         * link doesn't take the place of what is there. */
        static const char twice[2][72] = {
            "C2OINIT1\2\0\0\0\2\0\0\0" "\3\0\0\0\2\0\0\0\7\0\0\0\0\0\0\0zl\0\0\0\0\0\0/bin/sh\0"
            "\1\0\0\0\2\0\0\0\0\0\0\0\0\0\0\0zl\0\0\0\0\0",
            "C2OINIT1\2\0\0\0\1\0\0\0" "\3\0\0\0\3\0\0\0\2\0\0\0\0\0\0\0bin\0\0\0\0\0sh\0\0\0\0\0",
        };
        CHECK(initfs_unpack(twice[0], 72, "/", &bytes, 0) == C2O_ELOOP);
        CHECK(vfs_stat("/", S("/bin/sh"), &st) == 0 && st.size > 1000);
        CHECK(initfs_unpack(twice[1], 48, "/", &bytes, 0) == C2O_EEXIST);
        CHECK(vfs_unlink("/", S("/zl")) == 0);
        /* Nor does an entry inside a link to a directory, a level down either:
         * zd -> /bin, then zd/sh, zd/d, zd/s/x. */
        for (int i = 0; i < 4; i++) {
            static const char *const inside[] = { "zd/sh", "zd/d", "zd/l", "zd/s/x" };
            static const unsigned kind[] = { INITFS_FILE, INITFS_DIR, INITFS_LINK, INITFS_FILE };
            char a[96] = "C2OINIT1\2\0\0\0\2\0\0\0" "\3\0\0\0\2\0\0\0\4\0\0\0\0\0\0\0zd\0\0\0\0\0\0/bin";
            a[48] = (char)kind[i];
            a[52] = (char)strlen(inside[i]);
            memcpy(a + 64, inside[i], strlen(inside[i]));
            a[56] = kind[i] != INITFS_DIR;
            a[72] = kind[i] != INITFS_DIR ? 'x' : 0;
            CHECK(initfs_unpack(a, kind[i] == INITFS_DIR ? 72 : 80, "/", &bytes, 0) == C2O_ELOOP);
            CHECK(vfs_stat("/", S("/bin/sh"), &st) == 0 && st.size > 1000);
            CHECK(vfs_stat("/", S("/bin/d"), &st) == C2O_ENOENT && vfs_stat("/", S("/bin/l"), &st) == C2O_ENOENT);
            CHECK(vfs_unlink("/", S("/zd")) == 0);
        }
        /* The place itself may be reached by a link: that is the caller's. */
        CHECK(vfs_mkdir("/", S("/real")) == 0 && vfs_symlink("/", S("/real"), S("/way")) == 0);
        static const char one[] = "C2OINIT1\2\0\0\0\2\0\0\0" "\2\0\0\0\1\0\0\0\0\0\0\0\0\0\0\0d\0\0\0\0\0\0\0"
                                  "\1\0\0\0\3\0\0\0\0\0\0\0\0\0\0\0d/f\0\0\0\0";
        CHECK(initfs_unpack(one, sizeof one, "/way", &bytes, 0) == 2 && vfs_stat("/", S("/real/d/f"), &st) == 0);
        rm_rf("/real");
        CHECK(vfs_unlink("/", S("/way")) == 0);
        rm_rf("/bin"); rm_rf("/etc"); rm_rf("/tmp"); rm_rf("/share");   /* /share: K7's test packs */
        CHECK(count_dir("/") == 1);
    }
    /* The VFS lock never nests in itself; K9's descriptor-table lock is the
     * only one taken outside it (table, then VFS). */
    CHECK(max_depth == 2);
    CHECK(lock_depth == 0);

    /* --- fuzz against the model, under /m --- */
    model_init();
    fuzz(200000);
    int files = 0, dirs = 0;
    for (int i = 0; i < NP; i++) { files += mtype[i] == C2O_T_FILE; dirs += mtype[i] == C2O_T_DIR; }
    printf("vfs fuzz: 200000 operations, %d files and %d directories at the end\n", files, dirs);
    for (int i = NP - 1; i >= 0; i--) {
        if (mtype[i]) CHECK(vfs_unlink("/", S(mpath[i])) == 0);
        free(mdata[i]);
    }
    CHECK(count_dir("/") == 1);
    CHECK(ramfs_data_pages() == 0);

    /* Only the root directory node, its file system's record and the
     * mount paths stay: two heap pages (two size classes). */
    CHECK(free0 - pmm_free_pages() <= 2);
    free(arena);
    CHECK_DONE("vfs");
}
