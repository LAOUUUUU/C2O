/* Host tests for permissions in the VFS (U1): each operation by hand as
 * different users, then 300,000 random operations by random users on a
 * small tree, where a second, simple walk of a shadow tree says for each
 * one whether it had to be refused. On the real kernel heap and ramfs,
 * under ASan/UBSan. Our own code. */
#include "check.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "cred.h"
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
int64_t clock_file_ns(void) { return 0; }

static const struct cred *me;
const struct cred *vfs_cred(void) { return me; }

static struct cred ann = { .refs = 1, .uid = 1000, .gid = 100 }, bob = { .refs = 1, .uid = 1001, .gid = 100 },
                   eve = { .refs = 1, .uid = 1002, .gid = 102 },
                   any = { .refs = 1, .uid = 0, .gid = 0, .privs = C2O_PRIV_ALL & ~C2O_PRIV_AUDIT };

static int open_as(const struct cred *c, const char *p, unsigned flags, struct file **f) {
    me = c;
    int r = vfs_open("/", S(p), flags, f);
    me = 0;
    return r;
}
static int try_open(const struct cred *c, const char *p, unsigned flags) {
    struct file *f;
    int r = open_as(c, p, flags, &f);
    if (!r) vfs_close(f);
    return r;
}
#define AS(c, call) (me = (c), rr = (call), me = 0, rr)
static int rr;
#define R C2O_O_READ
#define W C2O_O_WRITE
#define NEW (C2O_O_WRITE | C2O_O_CREATE)

static int chmod_as(const struct cred *c, const char *p, uint32_t mode) {
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = mode };
    return AS(c, vfs_setattr("/", S(p), 0, &a));
}
static struct c2o_statx sx(const char *p) {
    struct c2o_statx x;
    CHECK(!vfs_statx("/", S(p), C2O_AT_NOFOLLOW, &x));
    return x;
}

static void by_hand(void) {
    struct c2o_statx x;
    CHECK(!vfs_mkdir("/", S("/tmp")) && !chmod_as(0, "/tmp", 01777) && !vfs_mkdir("/", S("/sys")));
    /* new things belong to who made them */
    CHECK(!try_open(&ann, "/tmp/a", NEW) && !AS(&ann, vfs_mkdir("/", S("/tmp/d"))) &&
          !AS(&ann, vfs_symlink("/", S("a"), S("/tmp/l"))));
    CHECK(sx("/tmp/a").uid == 1000 && sx("/tmp/a").gid == 100 && sx("/tmp/d").uid == 1000 && sx("/tmp/l").uid == 1000);
    CHECK(try_open(&ann, "/sys/x", NEW) == C2O_EACCES && AS(&ann, vfs_mkdir("/", S("/sys/d"))) == C2O_EACCES &&
          AS(&ann, vfs_symlink("/", S("a"), S("/sys/l"))) == C2O_EACCES && !try_open(&any, "/sys/x", NEW));
    /* reading and writing */
    CHECK(!try_open(&bob, "/tmp/a", R) && try_open(&bob, "/tmp/a", W) == C2O_EACCES &&
          try_open(&bob, "/tmp/a", R | W) == C2O_EACCES && try_open(&bob, "/tmp/a", NEW | C2O_O_TRUNC) == C2O_EACCES);
    CHECK(!chmod_as(&ann, "/tmp/a", 0600) && try_open(&bob, "/tmp/a", R) == C2O_EACCES && !try_open(&ann, "/tmp/a", R | W));
    CHECK(!chmod_as(&ann, "/tmp/a", 0060) && try_open(&ann, "/tmp/a", R) == C2O_EACCES && !try_open(&bob, "/tmp/a", R | W) &&
          try_open(&eve, "/tmp/a", R) == C2O_EACCES && !try_open(&any, "/tmp/a", R | W));
    CHECK(chmod_as(&bob, "/tmp/a", 0666) == C2O_EPRIV && chmod_as(&ann, "/tmp/a", 04755) == C2O_EINVAL);
    /* what a file was opened for holds while it is open */
    struct file *f = 0;
    char b[4] = "abc";
    struct iobuf io = IOBUF_KERNEL(b);
    CHECK(!chmod_as(&ann, "/tmp/a", 0644) && !open_as(&bob, "/tmp/a", R, &f) && !chmod_as(&ann, "/tmp/a", 0600));
    CHECK(AS(&bob, (int)vfs_read(f, &io, 3)) == 0 && AS(&bob, (int)vfs_write(f, &io, 3)) == C2O_EBADF);
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 0666 };
    CHECK(AS(&bob, vfs_fsetattr(f, &a)) == C2O_EPRIV && !AS(&ann, vfs_fsetattr(f, &a)));
    vfs_close(f);
    /* searching: every directory on the way needs x, also through links */
    CHECK(!try_open(&ann, "/tmp/d/f", NEW) && !chmod_as(&ann, "/tmp/d", 0700));
    CHECK(try_open(&bob, "/tmp/d/f", R) == C2O_EACCES && AS(&bob, vfs_statx("/", S("/tmp/d/f"), 0, &x)) == C2O_EACCES &&
          AS(&bob, vfs_statx("/", S("/tmp/d/none"), 0, &x)) == C2O_EACCES && !AS(&bob, vfs_statx("/", S("/tmp/d"), 0, &x)));
    CHECK(!AS(&bob, vfs_symlink("/", S("/tmp/d/f"), S("/tmp/in"))) && try_open(&bob, "/tmp/in", R) == C2O_EACCES);
    /* in a sticky directory a link leads only its owner (or the directory's) anywhere */
    CHECK(try_open(&ann, "/tmp/in", R) == C2O_EACCES && try_open(&any, "/tmp/in", R) == C2O_EACCES && !try_open(0, "/tmp/in", R));
    CHECK(!AS(&any, vfs_symlink("/", S("/tmp/d/f"), S("/tmp/sys"))) && !try_open(&ann, "/tmp/sys", R) && !vfs_unlink("/", S("/tmp/sys")));
    CHECK(!AS(&bob, vfs_statx("/", S("/tmp/in"), C2O_AT_NOFOLLOW, &x)));
    CHECK(!AS(&ann, vfs_symlink("/", S("/tmp/d/f"), S("/tmp/own"))) && !try_open(&ann, "/tmp/own", R) && !vfs_unlink("/", S("/tmp/own")));
    /* elsewhere anyone's link is followed */
    CHECK(!vfs_mkdir_mode("/", S("/tmp/open"), 0777) && !AS(&bob, vfs_symlink("/", S("/tmp/a"), S("/tmp/open/l"))) &&
          !try_open(&ann, "/tmp/open/l", R) && !vfs_unlink("/", S("/tmp/open/l")) && !vfs_unlink("/", S("/tmp/open")));
    char out[C2O_PATH_MAX];
    CHECK(AS(&bob, vfs_resolve_dir("/", S("/tmp/d"), out)) == C2O_EACCES && !AS(&ann, vfs_resolve_dir("/", S("/tmp/d"), out)));
    CHECK(try_open(&bob, "/tmp/d", R) == C2O_EACCES && !chmod_as(&ann, "/tmp/d", 0744) && !try_open(&bob, "/tmp/d", R) &&
          try_open(&bob, "/tmp/d/f", R) == C2O_EACCES);           /* list, but not enter */
    CHECK(!chmod_as(&ann, "/tmp/d", 0711) && try_open(&bob, "/tmp/d", R) == C2O_EACCES && !try_open(&bob, "/tmp/d/f", R));
    /* removing and renaming: the directory decides; in /tmp only one's own */
    CHECK(AS(&bob, vfs_unlink("/", S("/tmp/a"))) == C2O_EPRIV && AS(&bob, vfs_unlink("/", S("/tmp/d/f"))) == C2O_EACCES);
    CHECK(AS(&bob, vfs_rename("/", S("/tmp/a"), S("/tmp/z"), 0)) == C2O_EPRIV);
    CHECK(!try_open(&bob, "/tmp/b", NEW) && AS(&bob, vfs_rename("/", S("/tmp/b"), S("/tmp/a"), 0)) == C2O_EPRIV &&
          AS(&bob, vfs_rename("/", S("/tmp/b"), S("/tmp/d/b"), 0)) == C2O_EACCES && !AS(&bob, vfs_rename("/", S("/tmp/b"), S("/tmp/c"), 0)));
    CHECK(!chmod_as(&ann, "/tmp/d", 0777) && !AS(&bob, vfs_unlink("/", S("/tmp/d/f"))) && AS(&ann, vfs_unlink("/", S("/tmp/d"))) == 0);
    /* another name only for a file one could change */
    CHECK(!chmod_as(&ann, "/tmp/a", 0644));
    CHECK(AS(&bob, vfs_link("/", S("/tmp/a"), S("/tmp/a2"))) == C2O_EPRIV || rr == C2O_EROFS);
    /* a mode C2O has no bits for, at creation too */
    me = &bob;
    CHECK(vfs_open_mode("/", S("/tmp/suid"), NEW, 04755, &f) == C2O_EINVAL);
    me = 0;
    /* private from the first moment: a mode for mkdir, and mode 0 when it is meant */
    CHECK(!AS(&ann, vfs_mkdir_mode("/", S("/tmp/p"), 0700)) && (sx("/tmp/p").mode & 07777) == 0700 && sx("/tmp/p").uid == 1000);
    CHECK(!vfs_unlink("/", S("/tmp/p")) && !AS(&ann, vfs_mkdir_mode("/", S("/tmp/p"), 0)) && sx("/tmp/p").mode == 0755);
    CHECK(!vfs_unlink("/", S("/tmp/p")) && !AS(&ann, vfs_mkdir_mode("/", S("/tmp/p"), C2O_MODE_SET)) && !sx("/tmp/p").mode);
    CHECK(!vfs_unlink("/", S("/tmp/p")) && AS(&ann, vfs_mkdir_mode("/", S("/tmp/p"), 02755)) == C2O_EINVAL &&
          vfs_mkdir_mode("/", S("/tmp/p"), 0x20000) == C2O_EINVAL);
    CHECK(!vfs_open_mode("/", S("/tmp/p"), NEW, C2O_MODE_SET, &f) && !sx("/tmp/p").mode);
    vfs_close(f);
    CHECK(!vfs_unlink("/", S("/tmp/p")) && !vfs_open_mode("/", S("/tmp/p"), NEW, C2O_MODE_SET | 0640, &f) && sx("/tmp/p").mode == 0640);
    vfs_close(f);
    CHECK(!vfs_unlink("/", S("/tmp/p")));
    /* running */
    CHECK(!open_as(&bob, "/tmp/a", R, &f) && AS(&bob, vfs_may_run(f)) == C2O_EACCES && AS(&any, vfs_may_run(f)) == C2O_EACCES &&
          !vfs_may_run(f) && !chmod_as(&ann, "/tmp/a", 0755) && !AS(&bob, vfs_may_run(f)) && !AS(&any, vfs_may_run(f)));
    vfs_close(f);
    void *buf = 0;
    size_t n;
    CHECK(!chmod_as(&ann, "/tmp/a", 0700) && AS(&bob, vfs_read_file("/", S("/tmp/a"), 100, &buf, &n)) == C2O_EACCES &&
          !AS(&ann, vfs_read_file("/", S("/tmp/a"), 100, &buf, &n)));
    kfree(buf);
    /* append-only */
    struct cred aud = { .refs = 1, .uid = 1000, .gid = 100, .privs = C2O_PRIV_AUDIT };
    a = (struct c2o_setattr){ .mask = C2O_SET_FLAGS, .flags = C2O_ATTR_APPEND };
    CHECK(AS(&ann, vfs_setattr("/", S("/tmp/a"), 0, &a)) == C2O_EPRIV && !AS(&aud, vfs_setattr("/", S("/tmp/a"), 0, &a)) && try_open(&ann, "/tmp/a", W) == C2O_EPRIV &&
          try_open(&any, "/tmp/a", W | C2O_O_APPEND | C2O_O_TRUNC) == C2O_EPRIV && AS(&any, vfs_unlink("/", S("/tmp/a"))) == C2O_EPRIV);
    CHECK(!open_as(&ann, "/tmp/a", W | C2O_O_APPEND, &f) && AS(&ann, (int)vfs_write(f, &io, 3)) == 3 &&
          AS(&ann, vfs_ftruncate(f, 0)) == C2O_EPRIV && !vfs_ftruncate(f, 1));
    vfs_close(f);
    CHECK(AS(&any, vfs_rename("/", S("/tmp/a"), S("/tmp/q"), 0)) == C2O_EPRIV && AS(&any, vfs_rename("/", S("/tmp/c"), S("/tmp/a"), 0)) == C2O_EPRIV);
    static const char *const left[] = { "/tmp/a", "/tmp/c", "/tmp/l", "/tmp/in", "/tmp", "/sys/x", "/sys" };
    for (unsigned i = 0; i < sizeof left / sizeof left[0]; i++) CHECK(!vfs_unlink("/", S(left[i])));
}

/* What the ramfs hasn't: a device that asks for a privilege, and another
 * name for a file. A directory with a device "disk" and a file "f". */
static struct vnode odd_dir, odd_disk, odd_file, odd_sym;
static uint32_t odd_mode;
static int linked;
static int odd_lookup(struct vnode *d, const char *n, size_t l, struct vnode **out) {
    (void)d;
    *out = l == 4 && !memcmp(n, "disk", 4) ? &odd_disk : l == 1 && *n == 'f' ? &odd_file : l == 1 && *n == 's' ? &odd_sym : 0;
    if (!*out) return C2O_ENOENT;
    (*out)->refs++;
    return 0;
}
static int odd_link(struct vnode *d, const char *n, size_t l, struct vnode *t) {
    (void)d; (void)n; (void)l;
    CHECK(t == &odd_file || t == &odd_sym);
    return linked++, 0;
}
static void odd_statx(struct vnode *v, struct c2o_statx *x) {
    memset(x, 0, sizeof *x);
    x->type = (uint32_t)v->type;
    x->uid = v == &odd_dir ? 0 : 1000;
    x->gid = 100;
    x->mode = v == &odd_dir ? odd_mode : v == &odd_disk ? 0666 : v == &odd_sym ? 0777 : 0644;
}
static void odd(void) {
    static const struct vnode_ops ops = { .lookup = odd_lookup, .link = odd_link, .statx = odd_statx };
    odd_dir = (struct vnode){ &ops, 1, C2O_T_DIR, 0 };
    odd_disk = (struct vnode){ &ops, 1, C2O_T_DEV, C2O_PRIV_RAW_DISK };
    odd_file = (struct vnode){ &ops, 1, C2O_T_FILE, 0 };
    odd_mode = 0777;
    CHECK(!vfs_mkdir("/", S("/odd")) && !vfs_mount("/odd", &odd_dir));
    /* the mode says everyone, its owner is ann, and still only the privilege opens it */
    CHECK(try_open(&ann, "/odd/disk", R) == C2O_EPRIV && try_open(&bob, "/odd/disk", W) == C2O_EPRIV && !try_open(&any, "/odd/disk", R | W));
    struct cred disk = { .refs = 1, .uid = 1005, .privs = C2O_PRIV_RAW_DISK }, files = { .refs = 1, .uid = 1005, .privs = C2O_PRIV_FILES_ANY };
    CHECK(!try_open(&disk, "/odd/disk", R | W) && try_open(&files, "/odd/disk", R) == C2O_EPRIV);
    odd_disk.priv = 0;
    CHECK(!try_open(&bob, "/odd/disk", R | W));
    /* another name: the owner, or who may read and write it; and the directory must take it */
    CHECK(!AS(&ann, vfs_link("/", S("/odd/f"), S("/odd/g"))) && linked == 1);
    CHECK(AS(&bob, vfs_link("/", S("/odd/f"), S("/odd/g"))) == C2O_EPRIV && !AS(&files, vfs_link("/", S("/odd/f"), S("/odd/g"))) && linked == 2);
    odd_sym = (struct vnode){ &ops, 1, C2O_T_LINK, 0 };           /* a link's 0777 lets nobody else name it */
    CHECK(AS(&bob, vfs_link("/", S("/odd/s"), S("/odd/g"))) == C2O_EPRIV && !AS(&ann, vfs_link("/", S("/odd/s"), S("/odd/g"))));
    linked = 2;
    odd_mode = 0755;
    CHECK(AS(&ann, vfs_link("/", S("/odd/f"), S("/odd/g"))) == C2O_EACCES && linked == 2);
}

/* An overlay over a directory: each half keeps its own permissions. */
static void overlays(void) {
    static const int view;
    CHECK(!vfs_mkdir("/", S("/real")) && !vfs_mkdir("/", S("/real/sub")) && !try_open(0, "/real/sub/secret", NEW) &&
          !vfs_mkdir("/", S("/pack")) && !vfs_mkdir("/", S("/pack/sub")) && !try_open(0, "/pack/sub/open", NEW));
    CHECK(!vfs_overlay_add(&view, "/real", "/pack") && !chmod_as(0, "/real/sub", 0700));
    cur_view = &view;
    CHECK(!try_open(&any, "/real/sub/open", R) && !try_open(&any, "/real/sub/secret", R));
    CHECK(try_open(&bob, "/real/sub/secret", R) == C2O_EACCES && try_open(&bob, "/real/sub", R) == C2O_EACCES);
    cur_view = 0;
    CHECK(!chmod_as(0, "/real/sub", 0755) && !chmod_as(0, "/pack/sub", 0700));
    cur_view = &view;
    CHECK(try_open(&bob, "/real/sub/open", R) == C2O_EACCES && try_open(&bob, "/real/sub", R) == C2O_EACCES);
    cur_view = 0;
    CHECK(!chmod_as(0, "/pack/sub", 0755));
    cur_view = &view;
    CHECK(!try_open(&bob, "/real/sub/open", R) && !try_open(&bob, "/real/sub/secret", R) && !try_open(&bob, "/real/sub", R));
    cur_view = 0;
    vfs_overlay_drop(&view);
    static const char *const left[] = { "/real/sub/secret", "/real/sub", "/real", "/pack/sub/open", "/pack/sub", "/pack" };
    for (unsigned i = 0; i < sizeof left / sizeof left[0]; i++) CHECK(!vfs_unlink("/", S(left[i])));
}

/* ---- the shadow tree ---- */
#define NODES 13                    /* the root, 3 directories, 3 names in each */
static struct { int there, dir; uint32_t uid, gid, mode; } sh[NODES];
static int parent_of(int i) { return i < 4 ? 0 : 1 + (i - 4) / 3; }
static void path_of(int i, char *p) {
    if (i < 4) snprintf(p, 8, "/%c", 'a' + i - 1);
    else snprintf(p, 8, "/%c/%c", 'a' + parent_of(i) - 1, 'x' + (i - 4) % 3);
}
static uint32_t rnd(void) {
    static uint64_t s = 1181783497276652981ull;
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return (uint32_t)(s >> 20);
}
static int allowed(const struct cred *c, int i, unsigned want) {
    unsigned shift = c->uid == sh[i].uid ? 6 : c->gid == sh[i].gid ? 3 : 0;
    if (c->privs & C2O_PRIV_FILES_ANY) return !(want & 1) || sh[i].dir || (sh[i].mode & 0111);
    return ((sh[i].mode >> shift) & want) == want;
}
static int is_owner(const struct cred *c, int i) { return c->uid == sh[i].uid || (c->privs & C2O_PRIV_FILES_ANY); }
/* May c take i's name away? 0, or the refusal. */
static int taking(const struct cred *c, int i) {
    int d = parent_of(i);
    if (!allowed(c, d, 3)) return C2O_EACCES;
    return (sh[d].mode & 01000) && !is_owner(c, i) && !is_owner(c, d) ? C2O_EPRIV : 0;
}

static void fuzz(void) {
    static const struct cred *const who[] = { &ann, &bob, &eve, &any };
    int refused = 0, done = 0;
    sh[0].there = sh[0].dir = 1;
    sh[0].mode = 01777;
    CHECK(!chmod_as(0, "/", 01777));
    for (int n = 0; n < 300000; n++) {
        const struct cred *c = who[rnd() % 4];
        int i = 1 + (int)(rnd() % (NODES - 1)), d = parent_of(i), op = (int)(rnd() % 6), want = 0, got;
        char p[8], q[8];
        path_of(i, p);
        /* walking there: x on the root, and on the directory */
        int walk = !allowed(c, 0, 1) ? C2O_EACCES : d && !sh[d].there ? C2O_ENOENT : d && !allowed(c, d, 1) ? C2O_EACCES : 0;
        if (op == 0) {                                         /* make */
            if (walk) want = walk;
            else if (sh[i].there) want = C2O_EEXIST;
            else if (!allowed(c, d, 3)) want = C2O_EACCES;
            got = i < 4 ? AS(c, vfs_mkdir("/", S(p))) : try_open(c, p, NEW | C2O_O_EXCL);
            if (!want) { sh[i].there = 1; sh[i].dir = i < 4; sh[i].uid = c->uid; sh[i].gid = c->gid; sh[i].mode = i < 4 ? 0755 : 0644; }
        } else if (op == 1) {                                  /* open */
            unsigned bits = 1 + rnd() % 3;                      /* W, R or both */
            if (i < 4) bits = 2;
            want = walk ? walk : !sh[i].there ? C2O_ENOENT : !allowed(c, i, bits << 1) ? C2O_EACCES : 0;
            got = try_open(c, p, (bits & 2 ? R : 0) | (bits & 1 ? W : 0));
        } else if (op == 2) {                                  /* chmod */
            uint32_t m = rnd() & 01777;
            want = walk ? walk : !sh[i].there ? C2O_ENOENT : !is_owner(c, i) ? C2O_EPRIV : 0;
            got = chmod_as(c, p, m);
            if (!want) sh[i].mode = m;
        } else if (op == 3) {                                  /* chown */
            uint32_t u = who[rnd() % 4]->uid;
            struct c2o_setattr a = { .mask = C2O_SET_UID, .uid = u };
            want = walk ? walk : !sh[i].there ? C2O_ENOENT
                 : !is_owner(c, i) || (u != sh[i].uid && c != &any) ? C2O_EPRIV : 0;
            got = AS(c, vfs_setattr("/", S(p), 0, &a));
            if (!want) sh[i].uid = u;
        } else if (op == 4) {                                  /* remove */
            int full = 0;
            for (int k = 4; k < NODES; k++) full |= sh[k].there && parent_of(k) == i;
            want = walk ? walk : !sh[i].there ? C2O_ENOENT : (rr = taking(c, i)) ? rr : full ? C2O_ENOTEMPTY : 0;
            got = AS(c, vfs_unlink("/", S(p)));
            if (!want) sh[i].there = 0;
        } else {                                               /* rename a file over anything */
            int j = 4 + (int)(rnd() % (NODES - 4)), e = parent_of(j);
            if (i < 4 || i == j) continue;
            path_of(j, q);
            int walk2 = !sh[e].there ? C2O_ENOENT : !allowed(c, e, 1) ? C2O_EACCES : 0;
            want = walk ? walk : walk2 ? walk2 : !sh[i].there ? C2O_ENOENT : (rr = taking(c, i)) ? rr
                 : !allowed(c, e, 3) ? C2O_EACCES : sh[j].there ? taking(c, j) : 0;
            got = AS(c, vfs_rename("/", S(p), S(q), 0));
            if (!want) { sh[j] = sh[i]; sh[i].there = 0; }
        }
        refused += want == C2O_EACCES || want == C2O_EPRIV;
        done += !want;
        if (got != want) {
            fprintf(stderr, "step %d: op %d by %u on %s %s: got %d, want %d\n", n, op, c->uid, p, op == 5 ? q : "", got, want);
            CHECK(!"the shadow tree disagrees");
            return;
        }
    }
    CHECK(refused > 30000 && done > 30000);
    CHECK(lock_depth == 0);
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 32 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 32 * MiB } };
    CHECK(pmm_init(ram, 1, 0, 0, 0, ~0ull) == 0);
    struct vnode *root = ramfs_new();
    CHECK(root && !vfs_mount("/", root));
    by_hand();
    overlays();
    odd();
    fuzz();
    free(arena);
    CHECK_DONE("test_vfs_perm");
}
