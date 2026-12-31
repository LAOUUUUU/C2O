/* The virtual file system (vfs.h). Our own code; the vnode + mount table
 * shape is the classic one (Kleiman, "Vnodes: An Architecture for Multiple
 * File System Types in Sun UNIX", USENIX 1986), the details are ours.
 * K10 (decision 024): a component-by-component walk with symbolic links
 * spliced in lexically, mounts entered at any step, per-view overlays
 * (read-only unions), and the metadata calls. */
#include "c2o_abi.h"
#include "clock.h"
#include "initfs.h"
#include "kmalloc.h"
#include "cred.h"
#include "kmutex.h"
#include "path.h"
#include "uaccess.h"
#include "vfs.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
void panic(const char *fmt, ...);
#endif

static struct kmutex vfs_lock = KMUTEX_INIT("vfs");
#define LOCK()   kmutex_lock(&vfs_lock)
#define UNLOCK() kmutex_unlock(&vfs_lock)

int vfs_lock_held(void) { return kmutex_held(&vfs_lock); }

/* ---- I/O buffers ---- */

int io_check(const struct iobuf *io, size_t n, int write) {
    if (!io->pt) return 0;
    return uaccess_check(io->pt, io->addr, n, write) ? C2O_EFAULT : 0;
}

int io_out(const struct iobuf *io, uint64_t at, const void *src, size_t n) {
    if (!io->pt) {
        memcpy((uint8_t *)(uintptr_t)io->addr + at, src, n);
        return 0;
    }
    return copy_to_user(io->pt, io->addr + at, src, n) ? C2O_EFAULT : 0;
}

int io_in(const struct iobuf *io, uint64_t at, void *dst, size_t n) {
    if (!io->pt) {
        memcpy(dst, (const uint8_t *)(uintptr_t)io->addr + at, n);
        return 0;
    }
    return copy_from_user(io->pt, dst, io->addr + at, n) ? C2O_EFAULT : 0;
}

int io_zero(const struct iobuf *io, uint64_t at, size_t n) {
    static const uint8_t zeros[256];
    while (n) {
        size_t k = n < sizeof zeros ? n : sizeof zeros;
        int r = io_out(io, at, zeros, k);
        if (r) return r;
        at += k;
        n -= k;
    }
    return 0;
}

/* ---- vnodes and mounts ---- */

void vnode_get(struct vnode *v) { v->refs++; }

void vnode_put(struct vnode *v) {
    if (!v->refs) panic("vnode %p: reference count underflow", (void *)v);
    if (--v->refs == 0 && v->ops->release) v->ops->release(v);
}

static void put0(struct vnode *v) {
    if (v) vnode_put(v);
}

/* The mount table. A slot's index is its mounts' device number (dev - 1),
 * held by open files, so an unmount leaves its slot empty (root 0) for
 * the next mount instead of moving the others (D6). */
struct mount {
    char *path;                  /* canonical, heap */
    size_t len;
    struct vnode *root;          /* 0: a free slot */
    uint32_t kind;               /* C2O_FSK_*, from statfs at mount (0 if none) */
    int ro;                      /* read-only as mounted (statfs at mount; /dev/mounts takes no fs lock) */
    char src[24];                /* what it came from ("/dev/vd0p4"), or "" */
};
static struct mount mounts[VFS_MOUNTS];
static int nmounts;              /* slots used so far, free ones included */

/* The mount whose path is exactly abs[0..n), or -1. */
static int mount_at(const char *abs, size_t n) {
    for (int i = 0; i < nmounts; i++)
        if (mounts[i].root && mounts[i].len == n && !memcmp(mounts[i].path, abs, n)) return i;
    return -1;
}

/* A mount point below abs (not at it). */
static int mount_below(const char *abs) {
    size_t n = strlen(abs);
    for (int i = 0; i < nmounts; i++)
        if (mounts[i].root && mounts[i].len > n && !strncmp(mounts[i].path, abs, n) &&
            (mounts[i].path[n] == '/' || n == 1))
            return 1;
    return 0;
}

/* A mount point at abs or somewhere below it. */
static int busy(const char *abs) { return mount_at(abs, strlen(abs)) >= 0 || mount_below(abs); }

/* ---- overlays (vfs_overlay_add) ---- */

#define OVL_MAX 16
#define OVL_PER_KEY 8
static struct overlay {
    const void *key;
    const void *owner;           /* the module that added it (dropped with it), or 0 */
    char *prefix, *target;       /* canonical, heap */
    size_t plen;
} ovls[OVL_MAX];

static const struct overlay *overlay_at(const void *key, const char *abs, size_t n) {
    if (!key) return 0;
    for (int i = 0; i < OVL_MAX; i++)
        if (ovls[i].key == key && ovls[i].plen == n && !memcmp(ovls[i].prefix, abs, n)) return &ovls[i];
    return 0;
}

/* ---- the walk ---- */

/* One side of a name: the vnode (a reference) and its mount's number. */
struct side {
    struct vnode *v;
    uint32_t dev;
};

/* What resolve found. The last component's vnodes on the real side and
 * from an overlay (either may be 0), and with R_PARENT the directory
 * holding it on each side. The winner is the overlay's, if any. */
struct res {
    char *abs;                   /* the canonical path walked, links spliced in */
    struct side real, ovl;
    struct side preal, povl;     /* R_PARENT */
    const char *name;            /* R_PARENT: the last component (in abs); 0 for "/" */
    size_t nlen;
    int want_dir;                /* the path ended in '/': it must be a directory */
};
#define R_FOLLOW 1               /* follow a link in the last component */
#define R_PARENT 2               /* the last component may be missing; give its directory */

static void side_put(struct side *s) {
    put0(s->v);
    s->v = 0;
}

static void res_free(struct res *r) {
    side_put(&r->real);
    side_put(&r->ovl);
    side_put(&r->preal);
    side_put(&r->povl);
    path_put(r->abs);
    r->abs = 0;
}

static const struct side *winner(const struct res *r) { return r->ovl.v ? &r->ovl : &r->real; }
static int from_overlay(const struct res *r) { return r->ovl.v != 0; }

static void statx_of(struct vnode *v, uint32_t dev, struct c2o_statx *st);

/* ---- permissions (U1, cred.h) ---- */
static struct cred_file about(struct vnode *v) {
    struct c2o_statx st;
    statx_of(v, 0, &st);
    return (struct cred_file){ st.uid, st.gid, st.mode, st.flags, v->type == C2O_T_DIR };
}
static int may(struct vnode *v, unsigned want) {
    const struct cred *c = vfs_cred();
    if (!c) return 0;
    if (v->type == C2O_T_DEV && v->priv) return cred_has(c, v->priv) ? 0 : C2O_EPRIV;
    struct cred_file f = about(v);
    return cred_access(c, &f, want);
}
/* Search v, a directory on the way. */
static int may_search(struct vnode *v) {
    const struct cred *c = vfs_cred();
    return !c || !v || v->type != C2O_T_DIR || cred_has(c, C2O_PRIV_FILES_ANY) ? 0 : may(v, CRED_X);
}
/* Follow link, found in dir. Where everyone may make names but not remove
 * each other's (/tmp), a planted link could turn someone's own write
 * against a file of theirs: only links of the follower or the directory's
 * owner lead on. Also for FILES_ANY: it has the most to lose. */
static int may_follow(struct vnode *dir, struct vnode *link) {
    const struct cred *c = vfs_cred();
    if (!c) return 0;
    struct cred_file d = about(dir), l = about(link);
    return (d.mode & 01002) == 01002 && l.uid != c->uid && l.uid != d.uid ? C2O_EACCES : 0;
}
static int may_remove(struct vnode *dir, struct vnode *victim) {
    const struct cred *c = vfs_cred();
    if (!c) return 0;
    struct cred_file d = about(dir), f = about(victim);
    return cred_remove(c, &d, &f);
}
static int may_change(struct vnode *v, const struct c2o_setattr *a) {
    const struct cred *c = vfs_cred();
    if (!c) return 0;
    struct cred_file f = about(v);
    return cred_setattr(c, &f, a);
}
static int may_write_open(struct vnode *v, unsigned oflags) {
    const struct cred *c = vfs_cred();
    if (!c) return 0;
    struct cred_file f = about(v);
    return cred_write_open(c, &f, oflags);
}

static int is_dir(const struct vnode *v) { return v && v->type == C2O_T_DIR; }

/* Look name up in dir (if it is a directory): 0 and *out, or an error. */
static int look(const struct side *dir, const char *c, size_t l, struct side *out) {
    out->v = 0;
    out->dev = dir->dev;
    if (!dir->v) return C2O_ENOENT;
    if (dir->v->type != C2O_T_DIR || !dir->v->ops->lookup) return C2O_ENOTDIR;
    return dir->v->ops->lookup(dir->v, c, l, &out->v);
}

static int resolve_in(const void *view, const char *cwd, const char *path, size_t len, unsigned how,
                      struct res *r);

/* An overlay's target directory, walked without any overlay. */
static int overlay_root(const struct overlay *o, struct side *out) {
    struct res t;
    out->v = 0;
    int e = resolve_in(0, "/", o->target, strlen(o->target), R_FOLLOW, &t);
    if (!e && is_dir(t.real.v)) {
        *out = t.real;
        t.real.v = 0;
    }
    res_free(&t);
    return 0;
}

/* Replace the link at abs[start..end) by its target: abs becomes the
 * canonical form of (directory before the link) + target + the rest. */
static int splice(char *abs, size_t start, size_t end, struct vnode *link) {
    if (!link->ops->readlink) return C2O_EINVAL;
    char *t = path_get(), *base = path_get();
    int e = 0;
    if (!t || !base) {
        e = C2O_ENOMEM;
        goto out;
    }
    long n = link->ops->readlink(link, t, C2O_PATH_MAX);
    size_t rest = strlen(abs + end);
    if (n <= 0) e = n < 0 ? (int)n : C2O_ENOENT;
    else if ((size_t)n + rest >= C2O_PATH_MAX) e = C2O_ENAMETOOLONG;
    if (e) goto out;
    memcpy(t + n, abs + end, rest);              /* target + "/rest..." */
    size_t bl = start > 1 ? start - 1 : 1;       /* the directory holding the link */
    memcpy(base, abs, bl);
    base[bl] = 0;
    int l = path_resolve(base, t, (size_t)n + rest, abs);
    if (l < 0) e = l;
out:
    path_put(t);
    path_put(base);
    return e;
}

/* Turn (cwd, path) into vnodes, as the process with this view sees them.
 * Locked. On success the caller res_free()s r; on an error r holds
 * nothing. */
static int resolve_in(const void *view, const char *cwd, const char *path, size_t len, unsigned how,
                      struct res *r) {
    memset(r, 0, sizeof *r);
    if (!(r->abs = path_get())) return C2O_ENOMEM;
    int e = path_resolve(cwd, path, len, r->abs);
    if (e < 0) {
        path_put(r->abs);
        r->abs = 0;
        return e;
    }
    /* A trailing '/' (POSIX): the result must be a directory, so a link
     * there is followed. The canonical form has dropped the slash. */
    if (len > 1 && path[len - 1] == '/') {
        r->want_dir = 1;
        how |= R_FOLLOW;
    }
    int links = 0;
again:;
    int root = mount_at("/", 1);
    if (root < 0) {
        e = C2O_ENOENT;
        goto fail;
    }
    struct side cur = { mounts[root].root, (uint32_t)root + 1 }, cov = { 0, 0 };
    vnode_get(cur.v);
    size_t n = strlen(r->abs), pos = 1;
    while (pos < n) {
        size_t start = pos, end = pos;
        while (end < n && r->abs[end] != '/') end++;
        const char *c = r->abs + start;
        size_t l = end - start;
        int last = end == n;
        struct side nr, no = { 0, 0 };
        /* A merged directory shows both halves: both must let the caller in. */
        if ((e = may_search(cur.v)) || (e = may_search(cov.v))) {
            side_put(&cur);
            side_put(&cov);
            goto fail;
        }
        int er = look(&cur, c, l, &nr), eo = cov.v ? look(&cov, c, l, &no) : C2O_ENOENT;
        if (eo) no.v = 0;
        if (er) nr.v = 0;
        int m = mount_at(r->abs, end);
        if (m >= 0) {                                    /* a mount covers what's here */
            put0(nr.v);
            nr.v = mounts[m].root;
            nr.dev = (uint32_t)m + 1;
            vnode_get(nr.v);
            er = 0;
        }
        const struct overlay *o = overlay_at(view, r->abs, end);
        if (o) {                                         /* an overlay starts here */
            put0(no.v);
            overlay_root(o, &no);
            eo = no.v ? 0 : C2O_ENOENT;
        }
        if (no.v && nr.v && !(is_dir(no.v) && is_dir(nr.v))) side_put(&nr);   /* the overlay's entry hides it */
        struct vnode *w = no.v ? no.v : nr.v;
        if (!w) {
            int why = er != C2O_ENOENT ? er : eo != C2O_ENOENT ? eo : C2O_ENOENT;
            if (last && (how & R_PARENT) && why == C2O_ENOENT) {
                r->preal = cur;
                r->povl = cov;
                r->name = c;
                r->nlen = l;
                return 0;
            }
            side_put(&cur);
            side_put(&cov);
            e = why;
            goto fail;
        }
        if (w->type == C2O_T_LINK && (!last || (how & R_FOLLOW))) {
            e = may_follow(no.v ? cov.v : cur.v, w);
            vnode_get(w);                                /* keep the link while the rest goes */
            put0(nr.v);
            put0(no.v);
            side_put(&cur);
            side_put(&cov);
            if (!e) e = ++links > C2O_SYMLOOP_MAX ? C2O_ELOOP : splice(r->abs, start, end, w);
            vnode_put(w);
            if (e) goto fail;
            goto again;
        }
        if (!last && w->type != C2O_T_DIR) {
            put0(nr.v);
            put0(no.v);
            side_put(&cur);
            side_put(&cov);
            e = C2O_ENOTDIR;
            goto fail;
        }
        if (last && (how & R_PARENT)) {
            r->preal = cur;
            r->povl = cov;
            r->name = c;
            r->nlen = l;
        } else {
            side_put(&cur);
            side_put(&cov);
        }
        cur = nr;
        cov = no;
        pos = end + 1;
    }
    /* "/" itself, or the last component found. */
    r->real = cur;
    r->ovl = cov;
    if (r->want_dir && !is_dir(winner(r)->v)) {
        e = C2O_ENOTDIR;
        goto fail;
    }
    return 0;
fail:
    res_free(r);
    return e;
}

static int resolve(const char *cwd, const char *path, size_t len, unsigned how, struct res *r) {
    return resolve_in(vfs_view(), cwd, path, len, how, r);
}

int vfs_mount(const char *path, struct vnode *root) { return vfs_mount_src(path, root, 0); }

int vfs_mount_src(const char *path, struct vnode *root, const char *src) {
    int r = 0;
    size_t n = strlen(path);
    if (n >= C2O_PATH_MAX || path[0] != '/' || (src && strlen(src) >= sizeof mounts[0].src)) return C2O_EINVAL;
    char *p = 0;
    struct c2o_statfs st;
    memset(&st, 0, sizeof st);
    LOCK();
    if (root->ops->statfs) root->ops->statfs(root, &st);
    int slot = nmounts;
    for (int i = 1; i < nmounts && slot == nmounts; i++)    /* slot 0 is "/" for good */
        if (!mounts[i].root) slot = i;
    if (slot == VFS_MOUNTS) {
        r = C2O_ENOMEM;
    } else if (!nmounts) {
        if (n != 1) r = C2O_ENOENT;            /* "/" comes first */
        else if (!(p = kmalloc(2))) r = C2O_ENOMEM;
        else memcpy(p, "/", 2);
    } else {
        struct res res;
        r = resolve_in(0, "/", path, n, R_FOLLOW, &res);
        if (!r) {
            size_t l = strlen(res.abs);
            if (!is_dir(res.real.v)) r = C2O_ENOTDIR;
            else if (mount_at(res.abs, l) >= 0) r = C2O_EBUSY;
            else if (!(p = kmalloc(l + 1))) r = C2O_ENOMEM;
            else memcpy(p, res.abs, l + 1);
            res_free(&res);
        }
    }
    if (!r) {
        struct mount *m = &mounts[slot];
        m->path = p;
        m->len = strlen(p);
        m->root = root;
        m->kind = st.kind;
        m->ro = !!(st.flags & C2O_FS_RDONLY);
        memset(m->src, 0, sizeof m->src);
        if (src) memcpy(m->src, src, strlen(src));
        if (slot == nmounts) nmounts++;
    }
    UNLOCK();
    return r;
}

int vfs_umount(const char *cwd, const char *path, size_t len, unsigned flags) {
    if (flags) return C2O_EINVAL;
    struct res res;
    LOCK();
    int r = resolve(cwd, path, len, R_FOLLOW, &res);
    if (r) {
        UNLOCK();
        return r;
    }
    int m = mount_at(res.abs, strlen(res.abs));
    if (m < 0) r = C2O_EINVAL;                               /* not a mount point */
    else if (m == 0 || mount_below(res.abs)) r = C2O_EBUSY;   /* "/", or something mounted below it */
    res_free(&res);
    if (!r) {
        struct vnode *root = mounts[m].root;
        if (!root->ops->unmount) r = C2O_EINVAL;            /* devfs, 9p: there for good */
        else if (root->refs != 1) r = C2O_EBUSY;            /* someone holds the root (a sync, a lookup) */
        /* unmount: C2O_EBUSY and nothing done (files in it in use), or the
         * file system gone, root and all (0, or the error closing it met). */
        else if ((r = root->ops->unmount(root)) != C2O_EBUSY) {
            kfree(mounts[m].path);
            memset(&mounts[m], 0, sizeof mounts[m]);
        }
    }
    UNLOCK();
    return r;
}

/* ---- /dev/mounts: the table as text (D6) ---- */
static size_t put_esc(char *out, size_t at, size_t cap, const char *s) {
    for (; *s; s++) {
        char c = *s;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\\') {
            char e[4] = { '\\', (char)('0' + ((uint8_t)c >> 6)), (char)('0' + (((uint8_t)c >> 3) & 7)),
                          (char)('0' + ((uint8_t)c & 7)) };
            for (int k = 0; k < 4; k++, at++)
                if (at < cap) out[at] = e[k];
        } else {
            if (at < cap) out[at] = c;
            at++;
        }
    }
    return at;
}

/* "PATH KIND SOURCE rw|ro\n" per mount; its length (out holds the first cap bytes). Under vfs_lock. */
static size_t mounts_text(char *out, size_t cap) {
    static const char *const kinds[] = { "?", "ram", "dev", "c2fs", "9p", "exfat" };
    size_t at = 0;
    for (int i = 0; i < nmounts; i++) {
        struct mount *m = &mounts[i];
        if (!m->root) continue;
        const char *kind = m->kind < sizeof kinds / sizeof kinds[0] ? kinds[m->kind] : "?";
        at = put_esc(out, at, cap, m->path);
        if (at < cap) out[at] = ' ';
        at++;
        at = put_esc(out, at, cap, kind);
        if (at < cap) out[at] = ' ';
        at++;
        at = put_esc(out, at, cap, m->src[0] ? m->src : kind);
        const char *o = m->ro ? " ro\n" : " rw\n";
        for (int k = 0; k < 4; k++, at++)
            if (at < cap) out[at] = o[k];
    }
    return at;
}
static void mt_stat(struct vnode *v, struct c2o_stat *st) {
    (void)v;
    memset(st, 0, sizeof *st);
    st->type = C2O_T_FILE;
    st->size = mounts_text(0, 0);
}
static long mt_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v;
    size_t len = mounts_text(0, 0);
    if (off >= len) return 0;
    char *t = kmalloc(len);
    if (!t) return C2O_ENOMEM;
    mounts_text(t, len);
    if (n > len - off) n = (size_t)(len - off);
    int e = io_out(io, 0, t + off, n);
    kfree(t);
    return e ? e : (long)n;
}
static const struct vnode_ops mounts_ops = { .read = mt_read, .stat = mt_stat };
struct vnode vfs_mounts_node = { &mounts_ops, 1, C2O_T_FILE, 0 };

int vfs_mount_ram(const char *path, unsigned flags) {
    if (flags & ~(unsigned)RAMFS_FOLD) return C2O_EINVAL;
    struct vnode *root = ramfs_new_flags(flags);
    if (!root) return C2O_ENOMEM;
    int r = vfs_mount(path, root);
    if (r) ramfs_free_empty(root);
    return r;
}

int vfs_overlay_add(const void *key, const char *prefix, const char *target) {
    return vfs_overlay_add_owned(key, 0, prefix, target);
}

int vfs_overlay_add_owned(const void *key, const void *owner, const char *prefix, const char *target) {
    size_t pl = strlen(prefix), tl = strlen(target);
    if (!key || pl < 2 || tl < 1 || pl >= C2O_PATH_MAX || tl >= C2O_PATH_MAX) return C2O_EINVAL;
    char *cp = path_get();
    if (!cp) return C2O_ENOMEM;
    int bad = path_resolve("/", prefix, pl, cp) != (int)pl || strcmp(cp, prefix) ||
              path_resolve("/", target, tl, cp) != (int)tl || strcmp(cp, target);
    path_put(cp);
    if (bad) return C2O_EINVAL;                   /* both must be canonical */
    char *p = kmalloc(pl + 1), *t = kmalloc(tl + 1);
    int r = 0, slot = -1, mine = 0;
    LOCK();
    for (int i = 0; i < OVL_MAX; i++) {
        if (!ovls[i].key && slot < 0) slot = i;
        if (ovls[i].key == key) {
            mine++;
            if (!strcmp(ovls[i].prefix, prefix)) r = C2O_EEXIST;
        }
        /* a target may not lie under any prefix (no overlay of overlays) */
        if (ovls[i].key && !strncmp(target, ovls[i].prefix, ovls[i].plen) &&
            (target[ovls[i].plen] == 0 || target[ovls[i].plen] == '/'))
            r = r ? r : C2O_EINVAL;
    }
    if (!r && (!p || !t || slot < 0 || mine >= OVL_PER_KEY)) r = C2O_ENOMEM;
    if (!r) {
        memcpy(p, prefix, pl + 1);
        memcpy(t, target, tl + 1);
        ovls[slot] = (struct overlay){ key, owner, p, t, pl };
        p = t = 0;
    }
    UNLOCK();
    kfree(p);
    kfree(t);
    return r;
}

static void overlay_drop_if(const void *key, const void *owner) {
    LOCK();
    for (int i = 0; i < OVL_MAX; i++)
        if (ovls[i].key && (key ? ovls[i].key == key : ovls[i].owner == owner)) {
            kfree(ovls[i].prefix);
            kfree(ovls[i].target);
            ovls[i] = (struct overlay){ 0, 0, 0, 0, 0 };
        }
    UNLOCK();
}

void vfs_overlay_drop(const void *key) {
    if (key) overlay_drop_if(key, 0);
}

void vfs_overlay_drop_owner(const void *owner) {
    if (owner) overlay_drop_if(0, owner);
}

/* ---- open files ---- */

#define OPEN_FLAGS \
    (C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL | C2O_O_TRUNC | C2O_O_APPEND | C2O_O_NOFOLLOW)

/* Make name in r's parent directory (the real side): the new vnode. */
static uint32_t own_uid(void) { return vfs_cred() ? vfs_cred()->uid : 0; }
static uint32_t own_gid(void) { return vfs_cred() ? vfs_cred()->gid : 0; }

static int make(struct res *r, const struct vnode_new *nw, struct vnode **out) {
    if (!r->name) return C2O_EEXIST;                       /* "/" */
    if (r->want_dir && nw->type != C2O_T_DIR) return C2O_EISDIR;   /* "new/" names a directory */
    if (!r->preal.v) return r->povl.v ? C2O_EROFS : C2O_ENOENT;   /* the directory is only in the overlay */
    if (!r->preal.v->ops->create) return C2O_EROFS;
    int e = may(r->preal.v, CRED_W | CRED_X);
    if (e) return e;
    if (vfs_cred() && (nw->mode & 06000)) return C2O_EINVAL;   /* bits C2O doesn't have */
    return r->preal.v->ops->create(r->preal.v, r->name, r->nlen, nw, out);
}

int vfs_open_mode(const char *cwd, const char *path, size_t len, unsigned flags, uint32_t mode, struct file **out) {
    if ((flags & ~OPEN_FLAGS) || !(flags & (C2O_O_READ | C2O_O_WRITE))) return C2O_EINVAL;
    if (((flags & C2O_O_TRUNC) && !(flags & C2O_O_WRITE)) || ((flags & C2O_O_EXCL) && !(flags & C2O_O_CREATE)))
        return C2O_EINVAL;
    if (mode & ~(07777u | C2O_MODE_SET)) return C2O_EINVAL;
    struct file *f = kmalloc(sizeof *f);
    if (!f) return C2O_ENOMEM;
    /* O_EXCL and O_NOFOLLOW never follow a link in the last component. */
    unsigned how = (flags & C2O_O_CREATE ? R_PARENT : 0) | (flags & (C2O_O_EXCL | C2O_O_NOFOLLOW) ? 0 : R_FOLLOW);
    struct res r;
    struct vnode *v = 0, *under = 0;
    uint32_t dev = 0;
    int ovl = 0;
    LOCK();
    int e = resolve(cwd, path, len, how, &r);
    if (!e) {
        const struct side *w = winner(&r);
        if (w->v) {
            ovl = from_overlay(&r);
            if (flags & C2O_O_EXCL) e = C2O_EEXIST;
            else if (w->v->type == C2O_T_LINK) e = C2O_ELOOP;      /* NOFOLLOW met a link */
            else if (ovl && (flags & (C2O_O_WRITE | C2O_O_TRUNC))) e = C2O_EROFS;
            else if ((e = may(w->v, (flags & C2O_O_READ ? CRED_R : 0) | (flags & C2O_O_WRITE ? CRED_W : 0))) ||
                     (e = may_write_open(w->v, flags)) ||
                     (ovl && is_dir(w->v) && is_dir(r.real.v) && (e = may(r.real.v, CRED_R)))) {   /* it lists both halves */
            } else {
                v = w->v;
                vnode_get(v);
                dev = w->dev;
                if (ovl && is_dir(r.real.v)) {
                    under = r.real.v;
                    vnode_get(under);
                }
            }
        } else {
            struct vnode_new nw = { C2O_T_FILE, mode ? mode & 07777 : 0644, own_uid(), own_gid(), 0, 0 };
            e = make(&r, &nw, &v);
            dev = r.preal.dev;
        }
        res_free(&r);
    }
    if (!e && v->type == C2O_T_DIR && (flags & C2O_O_WRITE)) e = C2O_EISDIR;
    if (!e && v->type == C2O_T_FILE && (flags & C2O_O_TRUNC))
        e = v->ops->truncate ? v->ops->truncate(v, 0) : C2O_EROFS;
    if (e) {
        put0(v);
        put0(under);
    } else {
        f->refs = 1;
        f->flags = (flags & (C2O_O_READ | C2O_O_WRITE | C2O_O_APPEND)) | (ovl ? FILE_OVERLAY : 0);
        f->off = 0;
        f->v = v;
        f->under = under;
        f->dev = dev;
    }
    UNLOCK();
    /* G5: a device may refuse (an exclusive one already open). */
    if (!e && v->ops->open && (e = v->ops->open(v, f->flags))) {
        LOCK();
        vnode_put(v);
        put0(under);
        UNLOCK();
    }
    if (e) {
        kfree(f);
        return e;
    }
    *out = f;
    return 0;
}

int vfs_open(const char *cwd, const char *path, size_t len, unsigned flags, struct file **out) {
    return vfs_open_mode(cwd, path, len, flags, 0, out);
}

int vfs_file_new(struct vnode *v, unsigned flags, struct file **out) {
    struct file *f = kmalloc(sizeof *f);
    if (!f) return C2O_ENOMEM;
    f->refs = 1;
    f->flags = flags & (C2O_O_READ | C2O_O_WRITE);
    f->off = 0;
    f->v = v;
    f->under = 0;
    f->dev = 0;
    *out = f;
    return 0;
}

void vfs_close(struct file *f) {
    LOCK();
    if (!f->refs) panic("file %p closed too often", (void *)f);
    int last = --f->refs == 0;
    struct vnode *v = f->v;
    int hook = last && v->ops->close;
    if (!last && v->ops->dropped) v->ops->dropped(v, f->refs);
    if (last && !hook) vnode_put(v);
    if (last) put0(f->under);        /* K10: a merged directory's real half */
    UNLOCK();
    if (hook) {          /* G5: outside the lock (a device may sleep); the file's reference keeps v */
        v->ops->close(v);
        LOCK();
        vnode_put(v);
        UNLOCK();
    }
    if (last) kfree(f);
}

long vfs_devctl(struct file *f, uint32_t op, const struct iobuf *io, uint64_t len) {
    /* The caller's reference to f keeps the vnode; no lock (devices may sleep). */
    if (!f->v->ops->devctl) return C2O_EINVAL;
    /* Whom Ctrl-C ends is up to those who can read the console: one that only
     * prints there (a program's log) could leave a child behind that takes it. */
    if (op == C2O_DEVCTL_TTY_FOREGROUND && !(f->flags & C2O_O_READ)) return C2O_EBADF;
    return f->v->ops->devctl(f->v, op, io, len);
}

uint32_t vfs_archive_mode(const void *data, size_t len) {
    static const char magic[3][5] = { "\177ELF", "\xcf\xfa\xed\xfe", "\xca\xfe\xba\xbe" };   /* ELF, Mach-O, fat Mach-O */
    for (int i = 0; len >= 4 && i < 3; i++)
        if (!memcmp(data, magic[i], 4)) return 0755;
    return 0644;
}

int vfs_may_run(struct file *f) {
    LOCK();
    int e = may(f->v, CRED_X);
    UNLOCK();
    return e;
}

uint32_t vfs_file_refs(const struct file *f) {
    LOCK();
    uint32_t n = f->refs;
    UNLOCK();
    return n;
}

struct file *vfs_dup(struct file *f) {
    LOCK();
    f->refs++;
    UNLOCK();
    return f;
}

static uint64_t size_of(struct vnode *v) {
    struct c2o_stat st = { 0 };
    if (v->ops->stat) v->ops->stat(v, &st);
    return st.size;
}

/* Device I/O without vfs_lock; positioned devices (VOPS_POSITIONED) use
 * and move the file's offset. The range is reserved first (the offset
 * moves by n under the lock), so threads or processes sharing the open
 * file never read or write the same bytes; after a short or failed call
 * the offset is wound back to where the call stopped, unless someone else
 * moved it meanwhile. */
static long unlocked_io(struct file *f, int write, const struct iobuf *io, size_t n) {
    struct vnode *v = f->v;
    if (!(v->ops->flags & VOPS_POSITIONED)) return write ? v->ops->write(v, 0, io, n) : v->ops->read(v, 0, io, n);
    if (write && (f->flags & C2O_O_APPEND)) {
        /* D7: appends stay whole: the size and the write under the lock
         * (two appenders never land on the same bytes), and a size the
         * file system can't tell fails the write instead of meaning 0. */
        LOCK();
        uint64_t size = 0;
        int e = v->ops->size ? v->ops->size(v, &size) : (size = size_of(v), 0);
        long r = e ? e : v->ops->write(v, size, io, n);
        if (r > 0) f->off = size + (uint64_t)r;
        UNLOCK();
        return r;
    }
    LOCK();
    uint64_t off = f->off;
    f->off = off + n;
    UNLOCK();
    long r = write ? v->ops->write(v, off, io, n) : v->ops->read(v, off, io, n);
    uint64_t moved = r > 0 ? (uint64_t)r : 0;
    if (moved != n) {
        LOCK();
        if (f->off == off + n) f->off = off + moved;
        UNLOCK();
    }
    return r;
}

long vfs_read(struct file *f, const struct iobuf *io, size_t n) {
    struct vnode *v = f->v;
    if (!(f->flags & C2O_O_READ)) return C2O_EBADF;
    if (v->type == C2O_T_DIR) return C2O_EISDIR;
    if (!v->ops->read) return C2O_EINVAL;
    if (n > C2O_IO_MAX) n = C2O_IO_MAX;
    if (v->ops->flags & VOPS_UNLOCKED_IO) return unlocked_io(f, 0, io, n);
    LOCK();
    long r = v->ops->read(v, f->off, io, n);
    if (r > 0) f->off += (uint64_t)r;
    UNLOCK();
    return r;
}

/* K8: a read at off that leaves the file's offset alone (file mappings
 * read their pages this way, whoever else shares the open file). Regular
 * files only. */
long vfs_pread(struct file *f, uint64_t off, const struct iobuf *io, size_t n) {
    struct vnode *v = f->v;
    if (!(f->flags & C2O_O_READ)) return C2O_EBADF;
    if (v->type != C2O_T_FILE || !v->ops->read) return C2O_EINVAL;
    if (n > C2O_IO_MAX) n = C2O_IO_MAX;
    LOCK();
    long r = v->ops->read(v, off, io, n);
    UNLOCK();
    return r;
}

long vfs_write(struct file *f, const struct iobuf *io, size_t n) {
    struct vnode *v = f->v;
    if (!(f->flags & C2O_O_WRITE)) return C2O_EBADF;
    if (v->type == C2O_T_DIR) return C2O_EISDIR;
    if (!v->ops->write) return C2O_EROFS;
    if (n > C2O_IO_MAX) n = C2O_IO_MAX;
    if (v->ops->flags & VOPS_UNLOCKED_IO) return unlocked_io(f, 1, io, n);
    LOCK();
    if (f->flags & C2O_O_APPEND) f->off = size_of(v);
    long r = v->ops->write(v, f->off, io, n);
    if (r > 0) f->off += (uint64_t)r;
    UNLOCK();
    return r;
}

/* A merged directory's offsets: the overlay's entries by index, then (with
 * this bit) the real half's by index, skipping names the overlay has. */
#define UNDER_PHASE (1ull << 62)

long vfs_seek(struct file *f, int64_t off, int whence) {
    struct vnode *v = f->v;
    if ((v->type == C2O_T_DEV && !(v->ops->flags & VOPS_POSITIONED)) || v->type == C2O_T_PIPE ||
        v->type == C2O_T_SOCKET)
        return C2O_EINVAL;   /* devices, pipes and sockets are streams (block devices aren't) */
    long r;
    LOCK();
    uint64_t base = whence == C2O_SEEK_SET ? 0 : whence == C2O_SEEK_CUR ? f->off : size_of(v);
    if (whence < C2O_SEEK_SET || whence > C2O_SEEK_END || (v->type == C2O_T_DIR && whence != C2O_SEEK_SET)) {
        r = C2O_EINVAL;
    } else if ((off < 0 && (uint64_t)-(off + 1) + 1 > base) ||
               (off > 0 && (uint64_t)off > (uint64_t)INT64_MAX - base)) {
        r = C2O_EINVAL;                            /* before the start, or past what fits */
    } else {
        f->off = base + (uint64_t)off;
        r = (long)f->off;
    }
    UNLOCK();
    return r;
}

static void stat_from_x(const struct c2o_statx *x, struct c2o_stat *st) {
    st->type = x->type;
    st->nlink = x->nlink;
    st->size = x->size;
    st->ino = x->ino;
}

/* statx of v: the file system's, or one built from its stat. Locked. */
static void statx_of(struct vnode *v, uint32_t dev, struct c2o_statx *st) {
    memset(st, 0, sizeof *st);
    if (v->ops->statx) {
        v->ops->statx(v, st);
    } else {
        struct c2o_stat s = { 0 };
        if (v->ops->stat) v->ops->stat(v, &s);
        st->type = s.type;
        st->nlink = s.nlink;
        st->size = s.size;
        st->ino = s.ino;
        st->mode = v->type == C2O_T_DIR ? 0755 : 0666;
    }
    st->dev = dev;
}

static void stat_of(struct vnode *v, struct c2o_stat *st) {
    memset(st, 0, sizeof *st);
    if (v->ops->stat) {
        v->ops->stat(v, st);
    } else if (v->ops->statx) {
        struct c2o_statx x;
        statx_of(v, 0, &x);
        stat_from_x(&x, st);
    }
}

int vfs_fstat(struct file *f, struct c2o_stat *st) {
    LOCK();
    stat_of(f->v, st);
    UNLOCK();
    return 0;
}

int vfs_fstatx(struct file *f, struct c2o_statx *st) {
    LOCK();
    statx_of(f->v, f->dev, st);
    UNLOCK();
    return 0;
}

/* Is name (in an overlay directory) also one of ovl's entries? */
static int hidden_by(struct vnode *ovl, const char *name, size_t len) {
    struct vnode *x;
    if (!ovl->ops->lookup || ovl->ops->lookup(ovl, name, len, &x)) return 0;
    vnode_put(x);
    return 1;
}

int vfs_readdir(struct file *f, struct c2o_dirent *ent) {
    if (f->v->type != C2O_T_DIR) return C2O_ENOTDIR;
    if (!(f->flags & C2O_O_READ)) return C2O_EBADF;
    memset(ent, 0, sizeof *ent);
    LOCK();
    int r = 0;
    if (!(f->off & UNDER_PHASE)) {
        r = f->v->ops->readdir ? f->v->ops->readdir(f->v, f->off, ent) : 0;
        if (r == 1) f->off++;
        else if (f->under) f->off = UNDER_PHASE;
    }
    while (r != 1 && f->under && (f->off & UNDER_PHASE)) {
        memset(ent, 0, sizeof *ent);
        r = f->under->ops->readdir ? f->under->ops->readdir(f->under, f->off & ~UNDER_PHASE, ent) : 0;
        if (r != 1) break;
        f->off++;
        if (hidden_by(f->v, ent->name, ent->name_len)) r = 0;   /* the overlay's entry was listed */
    }
    UNLOCK();
    return r == 1 ? 1 : r < 0 ? r : 0;
}

/* ---- by path ---- */

int vfs_stat(const char *cwd, const char *path, size_t len, struct c2o_stat *st) {
    struct res r;
    memset(st, 0, sizeof *st);
    LOCK();
    int e = resolve(cwd, path, len, R_FOLLOW, &r);
    if (!e) {
        stat_of(winner(&r)->v, st);
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_statx(const char *cwd, const char *path, size_t len, unsigned flags, struct c2o_statx *st) {
    if (flags & ~(unsigned)C2O_AT_NOFOLLOW) return C2O_EINVAL;
    struct res r;
    memset(st, 0, sizeof *st);
    LOCK();
    int e = resolve(cwd, path, len, flags & C2O_AT_NOFOLLOW ? 0 : R_FOLLOW, &r);
    if (!e) {
        const struct side *w = winner(&r);
        statx_of(w->v, w->dev, st);
        res_free(&r);
    }
    UNLOCK();
    return e;
}

static int setattr_check(const struct c2o_setattr *a) {
    if ((a->mask & ~(uint32_t)C2O_SET_ALL) || ((a->mask & C2O_SET_MODE) && (a->mode & ~07777u)) ||
        ((a->mask & C2O_SET_FLAGS) && (a->flags & ~(uint32_t)C2O_ATTR_MASK)) ||
        ((a->mask & C2O_SET_ATIME) && (a->mask & C2O_SET_ATIME_NOW)) ||
        ((a->mask & C2O_SET_MTIME) && (a->mask & C2O_SET_MTIME_NOW)))
        return C2O_EINVAL;
    return 0;
}

int vfs_setattr(const char *cwd, const char *path, size_t len, unsigned flags, const struct c2o_setattr *a) {
    if ((flags & ~(unsigned)C2O_AT_NOFOLLOW) || setattr_check(a)) return C2O_EINVAL;
    struct res r;
    LOCK();
    int e = resolve(cwd, path, len, flags & C2O_AT_NOFOLLOW ? 0 : R_FOLLOW, &r);
    if (!e) {
        struct vnode *v = winner(&r)->v;
        e = from_overlay(&r) || !v->ops->setattr ? C2O_EROFS : may_change(v, a);
        if (!e) e = v->ops->setattr(v, a);
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_fsetattr(struct file *f, const struct c2o_setattr *a) {
    if (setattr_check(a)) return C2O_EINVAL;
    if ((f->flags & FILE_OVERLAY) || !f->v->ops->setattr) return C2O_EROFS;
    LOCK();
    int e = may_change(f->v, a);
    if (!e) e = f->v->ops->setattr(f->v, a);
    UNLOCK();
    return e;
}

int vfs_ftruncate(struct file *f, uint64_t size) {
    if (!(f->flags & C2O_O_WRITE)) return C2O_EBADF;
    if (f->v->type == C2O_T_DIR) return C2O_EISDIR;
    if (f->v->type != C2O_T_FILE) return C2O_EINVAL;
    if (size > (uint64_t)INT64_MAX) return C2O_EINVAL;
    if (!f->v->ops->truncate) return C2O_EROFS;
    LOCK();
    int e = may_write_open(f->v, C2O_O_WRITE | C2O_O_TRUNC);   /* append-only: not cut */
    if (!e) e = f->v->ops->truncate(f->v, size);
    UNLOCK();
    return e;
}

int vfs_statfs(const char *cwd, const char *path, size_t len, struct c2o_statfs *st) {
    struct res r;
    memset(st, 0, sizeof *st);
    LOCK();
    int e = resolve(cwd, path, len, R_FOLLOW, &r);
    if (!e) {
        const struct side *w = winner(&r);
        if (w->v->ops->statfs) {
            w->v->ops->statfs(w->v, st);
        } else {
            st->name_max = C2O_NAME_MAX;
            st->kind = C2O_FSK_DEV;
        }
        st->dev = w->dev;
        if (from_overlay(&r)) st->flags |= C2O_FS_RDONLY;
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_mkdir(const char *cwd, const char *path, size_t len) { return vfs_mkdir_mode(cwd, path, len, 0); }

int vfs_mkdir_mode(const char *cwd, const char *path, size_t len, uint32_t mode) {
    if (mode & ~(07777u | C2O_MODE_SET)) return C2O_EINVAL;
    struct res r;
    LOCK();
    int e = resolve(cwd, path, len, R_PARENT, &r);
    if (!e) {
        struct vnode *v;
        if (winner(&r)->v) e = C2O_EEXIST;
        else {
            struct vnode_new nw = { C2O_T_DIR, mode ? mode & 07777 : 0755, own_uid(), own_gid(), 0, 0 };
            if (!(e = make(&r, &nw, &v))) vnode_put(v);
        }
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_symlink(const char *cwd, const char *target, size_t tlen, const char *path, size_t len) {
    if (!tlen) return C2O_ENOENT;
    if (tlen >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;
    for (size_t i = 0; i < tlen; i++)
        if (!target[i]) return C2O_EINVAL;
    struct res r;
    LOCK();
    int e = resolve(cwd, path, len, R_PARENT, &r);
    if (!e) {
        struct vnode *v;
        if (winner(&r)->v) e = C2O_EEXIST;
        else {
            struct vnode_new nw = { C2O_T_LINK, 0777, own_uid(), own_gid(), target, tlen };
            if (!(e = make(&r, &nw, &v))) vnode_put(v);
        }
        res_free(&r);
    }
    UNLOCK();
    return e;
}

/* Another name for a file keeps it alive after its owner removed it: only
 * for someone who could change it anyway. */
static int may_link(struct vnode *v) {
    static const struct c2o_setattr nothing = { .mask = C2O_SET_FLAGS };
    if (!may_change(v, &nothing)) return 0;
    /* a link's own mode says nothing: only its owner's */
    return v->type == C2O_T_LINK || may(v, CRED_R | CRED_W) ? C2O_EPRIV : 0;
}

int vfs_link(const char *cwd, const char *old, size_t olen, const char *path, size_t len) {
    struct res a, b;
    LOCK();
    int e = resolve(cwd, old, olen, 0, &a);
    if (!e) {
        e = resolve(cwd, path, len, R_PARENT, &b);
        if (!e) {
            struct vnode *t = a.real.v;
            if (!b.name || busy(b.abs)) e = C2O_EBUSY;
            else if (winner(&b)->v) e = C2O_EEXIST;
            else if (from_overlay(&a) || (!b.preal.v && b.povl.v)) e = C2O_EROFS;
            else if (!t || !b.preal.v) e = C2O_ENOENT;
            else if (t->type == C2O_T_DIR) e = C2O_EISDIR;
            else if (b.want_dir) e = C2O_ENOTDIR;                /* "new/": a directory it can't be */
            else if (a.real.dev != b.preal.dev) e = C2O_EXDEV;
            else if (!b.preal.v->ops->link) e = C2O_EROFS;
            else if ((e = may(b.preal.v, CRED_W | CRED_X)) || (e = may_link(t))) {
            } else e = b.preal.v->ops->link(b.preal.v, b.name, b.nlen, t);
            res_free(&b);
        }
        res_free(&a);
    }
    UNLOCK();
    return e;
}

int vfs_fsync(struct file *f, unsigned flags) {
    if (flags & ~(unsigned)C2O_FSYNC_DATA) return C2O_EINVAL;
    struct vnode *v = f->v;
    if ((f->flags & FILE_OVERLAY) || !v->ops->fsync) return 0;   /* nothing kept to flush */
    return v->ops->fsync(v, flags);                              /* the open file keeps v */
}

int vfs_sync(void) {
    struct vnode *roots[VFS_MOUNTS];
    int n = 0, r = 0;
    LOCK();
    for (int i = 0; i < nmounts; i++)
        if (mounts[i].root && mounts[i].root->ops->fsync) {
            vnode_get(mounts[i].root);
            roots[n++] = mounts[i].root;
        }
    UNLOCK();
    for (int i = 0; i < n; i++) {
        int e = roots[i]->ops->fsync(roots[i], 0);
        if (e && !r) r = e;
    }
    LOCK();
    for (int i = 0; i < n; i++) vnode_put(roots[i]);
    UNLOCK();
    return r;
}

long vfs_readlink(const char *cwd, const char *path, size_t len, char *buf, size_t cap) {
    struct res r;
    LOCK();
    long e = resolve(cwd, path, len, 0, &r);
    if (!e) {
        struct vnode *v = winner(&r)->v;
        e = v->type != C2O_T_LINK || !v->ops->readlink ? C2O_EINVAL : v->ops->readlink(v, buf, cap);
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_unlink(const char *cwd, const char *path, size_t len) {
    struct res r;
    LOCK();
    int e = resolve(cwd, path, len, R_PARENT, &r);
    if (!e) {
        if (!r.name || busy(r.abs)) e = C2O_EBUSY;
        else if (!winner(&r)->v) e = C2O_ENOENT;
        else if (from_overlay(&r) || !r.preal.v->ops->remove) e = C2O_EROFS;
        else if ((e = may_remove(r.preal.v, r.real.v))) {
        } else {
            /* drop our own references first: the file system frees a
             * node with none */
            side_put(&r.real);
            e = r.preal.v->ops->remove(r.preal.v, r.name, r.nlen);
        }
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_rename(const char *cwd, const char *old, size_t olen, const char *new_, size_t nlen, unsigned flags) {
    if (flags & ~(unsigned)C2O_RENAME_NOREPLACE) return C2O_EINVAL;
    struct res a, b;
    LOCK();
    int e = resolve(cwd, old, olen, R_PARENT, &a);
    if (!e) {
        e = resolve(cwd, new_, nlen, R_PARENT, &b);
        if (!e) {
            if (!a.name || !b.name || busy(a.abs) || busy(b.abs)) e = C2O_EBUSY;
            else if (!winner(&a)->v) e = C2O_ENOENT;
            else if (from_overlay(&a) || from_overlay(&b) || (!b.preal.v && b.povl.v)) e = C2O_EROFS;
            else if (!b.preal.v) e = C2O_ENOENT;
            else if (a.preal.dev != b.preal.dev) e = C2O_EXDEV;
            else if (!a.preal.v->ops->rename) e = C2O_EROFS;
            else if ((e = may_remove(a.preal.v, a.real.v)) || (e = may(b.preal.v, CRED_W | CRED_X)) ||
                     (b.real.v && b.real.v != a.real.v && (e = may_remove(b.preal.v, b.real.v)))) {
            } else {
                side_put(&a.real);
                side_put(&b.real);
                e = a.preal.v->ops->rename(a.preal.v, a.name, a.nlen, b.preal.v, b.name, b.nlen, flags);
            }
            res_free(&b);
        }
        res_free(&a);
    }
    UNLOCK();
    return e;
}

int vfs_vnode(const char *cwd, const char *path, size_t len, struct vnode **out) {
    struct res r;
    LOCK();
    int e = resolve(cwd, path, len, R_FOLLOW, &r);
    if (!e) {
        *out = winner(&r)->v;
        vnode_get(*out);
        res_free(&r);
    }
    UNLOCK();
    return e;
}

void vfs_vnode_put(struct vnode *v) {
    LOCK();
    vnode_put(v);
    UNLOCK();
}

int vfs_resolve_dir(const char *cwd, const char *path, size_t len, char *out) {
    struct res r;
    LOCK();
    int e = resolve(cwd, path, len, R_FOLLOW, &r);
    if (!e) {
        if (!is_dir(winner(&r)->v)) e = C2O_ENOTDIR;
        else if ((e = may(winner(&r)->v, CRED_X))) {
        } else memcpy(out, r.abs, strlen(r.abs) + 1);
        res_free(&r);
    }
    UNLOCK();
    return e;
}

int vfs_read_file(const char *cwd, const char *path, size_t len, size_t max, void **buf, size_t *size) {
    struct res res;
    struct vnode *v = 0;
    uint8_t *b = 0;
    uint64_t n = 0;
    LOCK();
    int r = resolve(cwd, path, len, R_FOLLOW, &res);
    if (!r) {
        v = winner(&res)->v;
        vnode_get(v);
        res_free(&res);
        if (v->type == C2O_T_DIR) r = C2O_EISDIR;
        else if (v->type != C2O_T_FILE || !v->ops->read) r = C2O_EINVAL;
        else if ((r = may(v, CRED_R))) {
        } else if ((n = size_of(v)) > max) r = C2O_E2BIG;
    }
    if (!r) {
        /* The buffer (up to 4 MiB, zeroed) is made without the lock; our
         * reference keeps the file, and a size that changed meanwhile is
         * read as far as the buffer goes. */
        UNLOCK();
        b = kmalloc(n ? n : 1);
        LOCK();
        if (!b) r = C2O_ENOMEM;
        else if (size_of(v) < n) n = size_of(v);
    }
    if (v) {
        for (uint64_t done = 0; !r && done < n;) {
            struct iobuf io = IOBUF_KERNEL(b + done);
            long got = v->ops->read(v, done, &io, n - done);
            if (got <= 0) r = got < 0 ? (int)got : C2O_EINVAL;
            else done += (uint64_t)got;
        }
        vnode_put(v);
    }
    UNLOCK();
    if (r) {
        kfree(b);
        return r;
    }
    *buf = b;
    *size = n;
    return 0;
}

/* ---- descriptor tables ---- */

#define FD_LOCK(t)   kmutex_lock(&(t)->lock)
#define FD_UNLOCK(t) kmutex_unlock(&(t)->lock)
#define FD_MORE      (C2O_FD_MAX - FD_INLINE)

static int fd_ok(long fd) { return fd >= 0 && fd < C2O_FD_MAX; }

/* The slot for fd (fd_ok), or 0 when it is past the inline part and the
 * block isn't there. Table locked (or not yet shared). */
static struct file **slot_of(struct fdtable *t, long fd) {
    if (fd < FD_INLINE) return &t->fd[fd];
    return t->more ? &t->more[fd - FD_INLINE] : 0;
}

static struct file *file_at(struct fdtable *t, long fd) {
    struct file **s = slot_of(t, fd);
    return s ? *s : 0;
}

/* K10: make the block for fds past FD_INLINE: 0, or C2O_ENOMEM. */
static int grow(struct fdtable *t) {
    if (t->more) return 0;
    t->more = kmalloc(FD_MORE * sizeof *t->more);   /* zeroed */
    return t->more ? 0 : C2O_ENOMEM;
}

/* The lowest free fd (the block made if the inline part is full), or
 * C2O_EMFILE / C2O_ENOMEM. */
static int lowest_free(struct fdtable *t) {
    for (int i = 0; i < FD_INLINE; i++)
        if (!t->fd[i]) return i;
    int r = grow(t);
    if (r) return r;
    for (int i = 0; i < FD_MORE; i++)
        if (!t->more[i]) return FD_INLINE + i;
    return C2O_EMFILE;
}

int fd_install(struct fdtable *t, struct file *f) {
    FD_LOCK(t);
    int i = lowest_free(t);
    if (i >= 0) *slot_of(t, i) = f;
    FD_UNLOCK(t);
    return i;
}

int fd_install2(struct fdtable *t, struct file *a, struct file *b, int fds[2]) {
    FD_LOCK(t);
    int i = lowest_free(t), j = i < 0 ? i : C2O_EMFILE;
    if (i >= 0) {
        *slot_of(t, i) = a;
        j = lowest_free(t);
        if (j < 0) *slot_of(t, i) = 0;
        else *slot_of(t, j) = b;
    }
    FD_UNLOCK(t);
    if (j < 0) return j;
    fds[0] = i;
    fds[1] = j;
    return 0;
}

struct file *fd_get(struct fdtable *t, long fd) {
    if (!fd_ok(fd)) return 0;
    FD_LOCK(t);
    struct file *f = file_at(t, fd);
    if (f) vfs_dup(f);
    FD_UNLOCK(t);
    return f;
}

int fd_install_n(struct fdtable *t, struct file *const *f, int n, int *fds) {
    int i, e = 0;
    FD_LOCK(t);
    for (i = 0; i < n; i++) {
        if ((e = lowest_free(t)) < 0) break;
        fds[i] = e;
        *slot_of(t, e) = f[i];
    }
    int failed = i < n;
    for (int k = 0; k < i; k++) {
        if (failed) *slot_of(t, fds[k]) = 0;
        else vfs_dup(f[k]);              /* order: the table's lock, then vfs_lock */
    }
    FD_UNLOCK(t);
    return failed ? e : 0;
}

int fd_close(struct fdtable *t, long fd) {
    if (!fd_ok(fd)) return C2O_EBADF;
    FD_LOCK(t);
    struct file **s = slot_of(t, fd), *f = s ? *s : 0;
    if (s) *s = 0;
    FD_UNLOCK(t);
    if (!f) return C2O_EBADF;
    vfs_close(f);
    return 0;
}

int fd_close_file(struct fdtable *t, long fd, const struct file *f) {
    if (!fd_ok(fd)) return C2O_EBADF;
    FD_LOCK(t);
    struct file **s = slot_of(t, fd), *g = s ? *s : 0;
    int ours = g && g == f;
    if (ours) *s = 0;
    FD_UNLOCK(t);
    if (!ours) return C2O_EBADF;
    vfs_close(g);
    return 0;
}

void fd_close_all(struct fdtable *t) {
    for (int i = 0; i < C2O_FD_MAX; i++) fd_close(t, i);
    FD_LOCK(t);
    struct file **m = t->more;
    t->more = 0;
    FD_UNLOCK(t);
    kfree(m);
}

int fd_dup2(struct fdtable *t, long fd, long newfd) {
    if (!fd_ok(fd) || (newfd != -1 && !fd_ok(newfd))) return C2O_EBADF;
    struct file *old = 0;
    FD_LOCK(t);
    struct file *f = file_at(t, fd);
    int r = C2O_EBADF;
    if (f && newfd == fd) {
        r = (int)fd;
    } else if (f) {
        r = newfd == -1 ? lowest_free(t) : newfd >= FD_INLINE && grow(t) ? C2O_ENOMEM : (int)newfd;
        if (r >= 0) {
            struct file **s = slot_of(t, r);
            old = *s;
            *s = vfs_dup(f);
        }
    }
    FD_UNLOCK(t);
    if (old) vfs_close(old);   /* outside the table's lock: it may be the last reference */
    return r;
}

int fd_copy(struct fdtable *dst, struct fdtable *src, const int32_t *map, long n) {
    if (n < 0 || n > C2O_FD_MAX) return C2O_EINVAL;
    for (long i = 0; i < n; i++)
        if (map[i] < -1) return C2O_EINVAL;
    /* dst is new and not shared yet: its block is made before src's lock */
    for (long i = FD_INLINE; i < n; i++)
        if (map[i] >= 0 && grow(dst)) return C2O_ENOMEM;
    FD_LOCK(src);
    int r = 0;
    for (long i = 0; i < n && !r; i++)
        if (map[i] >= 0 && (!fd_ok(map[i]) || !file_at(src, map[i]))) r = C2O_EBADF;
    for (long i = 0; i < n && !r; i++)
        if (map[i] >= 0) *slot_of(dst, i) = vfs_dup(file_at(src, map[i]));
    FD_UNLOCK(src);
    if (r) {
        kfree(dst->more);
        dst->more = 0;
    }
    return r;
}

/* ---- the initial archive ---- */

/* Every directory on the way to abs[0, len), from base on (where the archive
 * goes), has to be one: an entry must not end up elsewhere through a link of
 * the archive's own. */
static int unpack_parents(const char *abs, int len, size_t base) {
    for (size_t i = base + 1; i < (size_t)len; i++) {
        struct c2o_statx st;
        if (abs[i] != '/') continue;
        int r = vfs_statx("/", abs, i, C2O_AT_NOFOLLOW, &st);
        if (r) return r;
        if (st.type != C2O_T_DIR) return st.type == C2O_T_LINK ? C2O_ELOOP : C2O_ENOTDIR;
    }
    return 0;
}

int initfs_unpack(const void *archive, size_t len, const char *dir, uint64_t *bytes, void (*passed)(const void *upto)) {
    struct initfs_iter it;
    struct initfs_entry e;
    if (initfs_open(&it, archive, len)) return C2O_ENOEXEC;
    int n = 0, r;
    *bytes = 0;
    char *abs = path_get();                    /* K10: 4 KiB, not on the kernel stack */
    if (!abs) return C2O_ENOMEM;
    while ((r = initfs_next(&it, &e)) == 1) {
        int l = path_resolve(dir, e.name, e.name_len, abs);
        if (l >= 0) r = unpack_parents(abs, l, (size_t)l - e.name_len - 1);
        if (l < 0 || r) {
            path_put(abs);
            return l < 0 ? l : r;
        }
        if (e.type == INITFS_DIR) {
            r = vfs_mkdir("/", abs, (size_t)l);
            if (!r && !strcmp(abs, "/tmp")) {   /* U1: everyone's, each removes only their own */
                struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 01777 };
                r = vfs_setattr("/", abs, (size_t)l, 0, &a);
            }
            if (r && r != C2O_EEXIST) {
                path_put(abs);
                return r;
            }
        } else if (e.type == INITFS_LINK) {
            r = vfs_symlink("/", (const char *)e.data, (size_t)e.size, abs, (size_t)l);
            if (r) {
                path_put(abs);
                return r;
            }
        } else {
            struct file *f;
            r = vfs_open_mode("/", abs, (size_t)l, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC | C2O_O_NOFOLLOW,
                              vfs_archive_mode(e.data, e.size), &f);
            if (r) {
                path_put(abs);
                return r;
            }
            for (uint64_t done = 0; done < e.size;) {
                struct iobuf io = IOBUF_KERNEL(e.data + done);
                long w = vfs_write(f, &io, e.size - done);
                if (w <= 0) {
                    vfs_close(f);
                    path_put(abs);
                    return w < 0 ? (int)w : C2O_ENOSPC;
                }
                done += (uint64_t)w;
            }
            vfs_close(f);
            *bytes += e.size;
        }
        n++;
        if (passed) passed(it.base + it.pos);
    }
    path_put(abs);
    return r < 0 ? C2O_ENOEXEC : n;
}
