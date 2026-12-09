/* The RAM file system (K6; K10: long and folded names, symbolic links,
 * owners, modes and times, rename, sparse files up to 512 GiB). Our own
 * code. Directories keep their entries in a list (in creation order) and
 * know their parent (rename refuses to move one under itself). A file's
 * data hangs off a radix tree of page-sized nodes, 512 slots each, up to
 * three levels: slot 0 for a hole (reads as zeros). Everything here runs
 * under vfs_lock (vfs.h).
 *
 * A node lives while it is in a directory (linked) or someone holds a
 * reference: a file unlinked while open keeps its data until the last
 * close. A file's first NDIRECT pages hang off the node itself, so small
 * files need no tree pages. An instance made with RAMFS_FOLD compares names by their folded
 * form (fold.h), keeps each name as it was given, and refuses names that
 * aren't WTF-8 (C2O_EILSEQ). Decision 024. */
#include "c2o_abi.h"
#include "clock.h"
#include "fold.h"
#include "kmalloc.h"
#include "pmm.h"
#include "vfs.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
void panic(const char *fmt, ...);
#endif

#define PAGE 4096ull
#define SLOTS 512ull                    /* entries in a radix node */
#define MAX_DEPTH 3                     /* 512^3 pages = 512 GiB */
#define NDIRECT 16                      /* pages in the node itself: files up to 64 KiB need no tree */
_Static_assert(RAMFS_FILE_MAX == PAGE * SLOTS * SLOTS * SLOTS, "the radix tree covers RAMFS_FILE_MAX");
#define DAY_NS (86400ll * 1000000000ll)

/* All ramfs data together (file pages and the tree nodes above them) may
 * take at most half of RAM, so files can't starve processes, stacks and
 * the heap. */
static uint64_t quota_pages(void) { return pmm_total_pages() / 2; }

struct rfs {
    unsigned flags;                     /* RAMFS_FOLD */
    uint64_t nodes;                     /* linked or referenced nodes */
};

struct rnode {
    struct vnode v;                     /* first: a vnode pointer is an rnode pointer */
    struct rnode *child, *next;         /* directory entries */
    struct rnode *parent;               /* directories: the one holding it */
    struct rfs *fs;
    uint64_t ino, size;
    uint64_t direct[NDIRECT];           /* files: their first pages */
    uint64_t root;                      /* files: the radix tree's top node (pages NDIRECT on), 0 if none */
    uint64_t pages;                     /* files: data pages it holds */
    char *name, *key;                   /* key: the folded name (== name without folding) */
    char *target;                       /* links: the target, size bytes */
    uint32_t mode, uid, gid, flags;
    int64_t t[4];                       /* access, modify, change, birth */
    uint16_t nlen, klen;
    uint8_t depth;                      /* radix levels, 0 = no data */
    uint8_t linked;
};
enum { TA, TM, TC, TB };

static const struct vnode_ops ramfs_ops;
static uint64_t next_ino = 1, data_pages, meta_pages;
/* Heap bytes ramfs holds (nodes, names, keys, link targets): they count
 * against the same quota, so empty files and long links can't fill the
 * kernel heap. */
static uint64_t heap_bytes;

uint64_t ramfs_data_pages(void) { return data_pages + meta_pages; }

static uint64_t used_pages(void) { return data_pages + meta_pages + (heap_bytes + PAGE - 1) / PAGE; }
/* Room for more heap bytes under the quota? Then count them. */
static int heap_take(uint64_t n) {
    if (used_pages() + (n + PAGE - 1) / PAGE > quota_pages()) return 0;
    heap_bytes += n;
    return 1;
}
static void heap_give(uint64_t n) { heap_bytes -= n; }

static struct rnode *R(struct vnode *v) { return (struct rnode *)v; }
static int folds(const struct rnode *n) { return n->fs->flags & RAMFS_FOLD; }
static uint64_t *pg_va(uint64_t pa) { return (uint64_t *)pmm_va(pa); }

static uint64_t new_page(uint64_t *counter) {
    if (used_pages() >= quota_pages()) return 0;
    uint64_t pa = pmm_alloc(0);
    if (!pa) return 0;
    memset(pmm_va(pa), 0, PAGE);
    (*counter)++;
    return pa;
}

static void put_page(uint64_t pa, uint64_t *counter) {
    if (pmm_free(pa, 0)) panic("ramfs: page %p wasn't allocated", (void *)pa);
    (*counter)--;
}

/* ---- the radix tree of a file's pages ---- */

/* The slot for page pg, made if alloc (0 when it can't be, or isn't there). */
static uint64_t *slot(struct rnode *f, uint64_t pg, int alloc) {
    if (pg < NDIRECT) return &f->direct[pg];
    pg -= NDIRECT;                      /* the tree's own numbering */
    if (pg >= SLOTS * SLOTS * SLOTS) return 0;
    while (pg >= (f->depth ? 1ull << (9 * f->depth) : 0)) {   /* grow a level on top */
        if (!alloc) return 0;
        uint64_t top = new_page(&meta_pages);
        if (!top) return 0;
        if (f->root) pg_va(top)[0] = f->root;
        f->root = top;
        f->depth++;
    }
    uint64_t *n = pg_va(f->root);
    for (unsigned level = f->depth; level > 1; level--) {
        uint64_t *s = &n[(pg >> (9 * (level - 1))) & (SLOTS - 1)];
        if (!*s) {
            if (!alloc || !(*s = new_page(&meta_pages))) return 0;
        }
        n = pg_va(*s);
    }
    return &n[pg & (SLOTS - 1)];
}

/* Free the pages with index >= from under node (level 1 holds data pages),
 * and the nodes that lie wholly at or past from. */
static void free_from(struct rnode *f, uint64_t node, unsigned level, uint64_t base, uint64_t from) {
    uint64_t *n = pg_va(node), span = 1ull << (9 * (level - 1));
    for (uint64_t i = 0; i < SLOTS; i++) {
        uint64_t b = base + i * span;
        if (!n[i] || b + span <= from) continue;
        if (level == 1) {
            put_page(n[i], &data_pages);
            f->pages--;
        } else {
            free_from(f, n[i], level - 1, b, from);
            if (b < from) continue;             /* partly kept */
            put_page(n[i], &meta_pages);
        }
        n[i] = 0;
    }
}

static void free_data(struct rnode *f, uint64_t from_page) {
    for (uint64_t i = from_page; i < NDIRECT; i++)
        if (f->direct[i]) {
            put_page(f->direct[i], &data_pages);
            f->direct[i] = 0;
            f->pages--;
        }
    if (!f->root) return;
    uint64_t from = from_page > NDIRECT ? from_page - NDIRECT : 0;
    free_from(f, f->root, f->depth, 0, from);
    if (!from) {
        put_page(f->root, &meta_pages);
        f->root = 0;
        f->depth = 0;
    }
}

/* ---- nodes ---- */

static int64_t now(void) { return clock_file_ns(); }

static void touch(struct rnode *n, unsigned which) {   /* bit i: time i */
    int64_t t = now();
    for (unsigned i = 0; i < 4; i++)
        if (which & (1u << i)) n->t[i] = t;
}
#define T_CHANGED ((1u << TM) | (1u << TC))

/* The heap bytes a node's name (and separate key) take. */
static uint64_t name_bytes(const struct rnode *n) {
    return n->name ? kmalloc_footprint(n->nlen + 1u) + (n->key != n->name ? kmalloc_footprint(n->klen + 1u) : 0) : 0;
}
/* What a node and its link target take from the heap. */
static uint64_t node_bytes(size_t target_len) {
    return kmalloc_footprint(sizeof(struct rnode)) + (target_len ? kmalloc_footprint(target_len) : 0);
}

static void free_node(struct rnode *n) {
    free_data(n, 0);
    heap_give(node_bytes(n->target ? (n->size ? n->size : 1) : 0) + name_bytes(n));
    if (n->key != n->name) kfree(n->key);
    kfree(n->name);
    kfree(n->target);
    n->fs->nodes--;
    kfree(n);
}

/* The folded key of name (into buf, FOLD_OUT_MAX(C2O_NAME_MAX) bytes) or
 * name itself: its length, C2O_EILSEQ or C2O_ENAMETOOLONG. */
static int key_of(const struct rnode *dir, const char *name, size_t len, char *buf, const char **key) {
    if (len == 0 || len > C2O_NAME_MAX) return C2O_ENAMETOOLONG;
    if (!folds(dir)) {
        *key = name;
        return (int)len;
    }
    *key = buf;
    return fold_name(name, len, buf, FOLD_OUT_MAX(C2O_NAME_MAX));
}

static struct rnode *find(struct rnode *dir, const char *key, size_t klen, struct rnode ***link) {
    struct rnode **pp = &dir->child;
    for (; *pp; pp = &(*pp)->next)
        if ((*pp)->klen == klen && !memcmp((*pp)->key, key, klen)) break;
    if (link) *link = pp;
    return *pp;
}

/* A name and its key in new heap blocks: 0 or C2O_ENOSPC. */
static int name_copy(const struct rnode *dir, const char *name, size_t len, const char *key, size_t klen, char **nm,
                     char **ky) {
    uint64_t cost = kmalloc_footprint(len + 1) + (folds(dir) ? kmalloc_footprint(klen + 1) : 0);
    *nm = 0;
    if (!heap_take(cost)) return C2O_ENOSPC;
    *nm = kmalloc(len + 1);
    *ky = *nm;
    if (*nm && folds(dir) && !(*ky = kmalloc(klen + 1))) {
        kfree(*nm);
        *nm = 0;
    }
    if (!*nm) {
        heap_give(cost);
        return C2O_ENOSPC;
    }
    memcpy(*nm, name, len);
    (*nm)[len] = 0;
    if (*ky != *nm) {
        memcpy(*ky, key, klen);
        (*ky)[klen] = 0;
    }
    return 0;
}

static void name_set(struct rnode *n, char *nm, size_t len, char *ky, size_t klen) {
    heap_give(name_bytes(n));                      /* the new name was taken by name_copy */
    if (n->key != n->name) kfree(n->key);
    kfree(n->name);
    n->name = nm;
    n->key = ky;
    n->nlen = (uint16_t)len;
    n->klen = (uint16_t)klen;
}

static int r_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    char buf[FOLD_OUT_MAX(C2O_NAME_MAX)];
    const char *key;
    int kl = key_of(R(dir), name, len, buf, &key);
    if (kl < 0) return kl == C2O_ENAMETOOLONG ? C2O_ENOENT : kl;
    struct rnode *n = find(R(dir), key, (size_t)kl, 0);
    if (!n) return C2O_ENOENT;
    vnode_get(&n->v);
    *out = &n->v;
    return 0;
}

static int r_create(struct vnode *dir, const char *name, size_t len, const struct vnode_new *nw, struct vnode **out) {
    struct rnode *d = R(dir);
    if (!d->linked) return C2O_ENOENT;              /* removed while we held it */
    if (nw->type != C2O_T_FILE && nw->type != C2O_T_DIR && nw->type != C2O_T_LINK) return C2O_EINVAL;
    char buf[FOLD_OUT_MAX(C2O_NAME_MAX)];
    const char *key;
    int kl = key_of(d, name, len, buf, &key);
    if (kl < 0) return kl;
    struct rnode **link;
    if (find(d, key, (size_t)kl, &link)) return C2O_EEXIST;
    uint64_t extra = node_bytes(nw->type == C2O_T_LINK ? (nw->target_len ? nw->target_len : 1) : 0);
    if (!heap_take(extra)) return C2O_ENOSPC;
    struct rnode *n = kmalloc(sizeof *n);
    if (!n) {
        heap_give(extra);
        return C2O_ENOSPC;
    }
    if (name_copy(d, name, len, key, (size_t)kl, &n->name, &n->key)) {
        heap_give(extra);
        kfree(n);
        return C2O_ENOSPC;
    }
    n->nlen = (uint16_t)len;
    n->klen = (uint16_t)kl;
    if (nw->type == C2O_T_LINK) {
        if (!(n->target = kmalloc(nw->target_len ? nw->target_len : 1))) {
            name_set(n, 0, 0, 0, 0);
            heap_give(extra);
            kfree(n);
            return C2O_ENOSPC;
        }
        memcpy(n->target, nw->target, nw->target_len);
        n->size = nw->target_len;
    }
    n->v.ops = &ramfs_ops;
    n->v.type = nw->type;
    n->v.refs = 1;
    n->fs = d->fs;
    n->fs->nodes++;
    n->ino = next_ino++;
    n->nlen = (uint16_t)len;
    n->klen = (uint16_t)kl;
    n->mode = nw->mode & 07777;
    n->uid = nw->uid;
    n->gid = nw->gid;
    n->parent = nw->type == C2O_T_DIR ? d : 0;
    n->linked = 1;
    touch(n, 0xf);
    touch(d, T_CHANGED);
    *link = n;                                     /* at the end: creation order */
    *out = &n->v;
    return 0;
}

static void unlink_node(struct rnode *dir, struct rnode **link) {
    struct rnode *n = *link;
    *link = n->next;
    n->next = 0;
    n->linked = 0;
    n->parent = 0;
    touch(n, 1u << TC);
    touch(dir, T_CHANGED);
    if (!n->v.refs) free_node(n);
}

static int r_remove(struct vnode *dir, const char *name, size_t len) {
    char buf[FOLD_OUT_MAX(C2O_NAME_MAX)];
    const char *key;
    int kl = key_of(R(dir), name, len, buf, &key);
    if (kl < 0) return kl == C2O_ENAMETOOLONG ? C2O_ENOENT : kl;
    struct rnode **link;
    struct rnode *n = find(R(dir), key, (size_t)kl, &link);
    if (!n) return C2O_ENOENT;
    if (n->v.type == C2O_T_DIR && n->child) return C2O_ENOTEMPTY;
    unlink_node(R(dir), link);
    return 0;
}

static int r_rename(struct vnode *odir, const char *oname, size_t olen, struct vnode *ndir, const char *nname,
                    size_t nlen, unsigned flags) {
    struct rnode *od = R(odir), *nd = R(ndir);
    if (od->fs != nd->fs) return C2O_EXDEV;
    if (!nd->linked) return C2O_ENOENT;
    char obuf[FOLD_OUT_MAX(C2O_NAME_MAX)], nbuf[FOLD_OUT_MAX(C2O_NAME_MAX)];
    const char *okey, *nkey;
    int okl = key_of(od, oname, olen, obuf, &okey);
    if (okl < 0) return okl == C2O_ENAMETOOLONG ? C2O_ENOENT : okl;
    int nkl = key_of(nd, nname, nlen, nbuf, &nkey);
    if (nkl < 0) return nkl;
    struct rnode **olink, **nlink;
    struct rnode *n = find(od, okey, (size_t)okl, &olink);
    if (!n) return C2O_ENOENT;
    struct rnode *t = find(nd, nkey, (size_t)nkl, &nlink);
    char *nm, *ky;
    if (t == n) {                                  /* the same entry: maybe a new spelling */
        if (n->nlen == nlen && !memcmp(n->name, nname, nlen)) return 0;
        if (name_copy(nd, nname, nlen, nkey, (size_t)nkl, &nm, &ky)) return C2O_ENOSPC;
        name_set(n, nm, nlen, ky, (size_t)nkl);
        touch(n, 1u << TC);
        touch(od, T_CHANGED);
        return 0;
    }
    if (t && (flags & C2O_RENAME_NOREPLACE)) return C2O_EEXIST;
    if (n->v.type == C2O_T_DIR)
        for (struct rnode *d = nd; d; d = d->parent)
            if (d == n) return C2O_EINVAL;         /* under itself */
    if (t) {
        if (n->v.type == C2O_T_DIR && t->v.type != C2O_T_DIR) return C2O_ENOTDIR;
        if (n->v.type != C2O_T_DIR && t->v.type == C2O_T_DIR) return C2O_EISDIR;
        if (t->v.type == C2O_T_DIR && t->child) return C2O_ENOTEMPTY;
    }
    if (name_copy(nd, nname, nlen, nkey, (size_t)nkl, &nm, &ky)) return C2O_ENOSPC;
    if (t) {
        unlink_node(nd, nlink);
        /* the old entry may have sat right before n in the same list */
        find(od, okey, (size_t)okl, &olink);
        find(nd, nkey, (size_t)nkl, &nlink);
    }
    *olink = n->next;                              /* out of the old directory */
    n->next = 0;
    if (od == nd) find(nd, nkey, (size_t)nkl, &nlink);   /* the list changed under nlink */
    name_set(n, nm, nlen, ky, (size_t)nkl);
    *nlink = n;                                    /* at the end of the new one */
    if (n->v.type == C2O_T_DIR) n->parent = nd;
    touch(n, 1u << TC);
    touch(od, T_CHANGED);
    touch(nd, T_CHANGED);
    return 0;
}

static int r_readdir(struct vnode *dir, uint64_t index, struct c2o_dirent *out) {
    struct rnode *n = R(dir)->child;
    while (n && index--) n = n->next;
    if (!n) return 0;
    out->type = (uint32_t)n->v.type;
    out->name_len = n->nlen;
    out->size = n->size;
    memcpy(out->name, n->name, n->nlen);
    out->name[n->nlen] = 0;
    return 1;
}

static long r_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    struct rnode *f = R(v);
    if (off >= f->size) return 0;
    if (n > f->size - off) n = (size_t)(f->size - off);
    size_t done = 0;
    while (done < n) {
        uint64_t at = off + done, pg = at / PAGE, within = at % PAGE;
        size_t chunk = (size_t)(PAGE - within);
        if (chunk > n - done) chunk = n - done;
        uint64_t *s = slot(f, pg, 0);
        int r = s && *s ? io_out(io, done, (const uint8_t *)pmm_va(*s) + within, chunk) : io_zero(io, done, chunk);
        if (r) return done ? (long)done : r;
        done += chunk;
    }
    /* Access time, cheaply: only when it is older than the last change or
     * a day old. */
    int64_t t = now();
    if (done && (f->t[TA] <= f->t[TM] || t - f->t[TA] > DAY_NS)) f->t[TA] = t;
    return (long)done;
}

static long r_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    struct rnode *f = R(v);
    if (off >= RAMFS_FILE_MAX) return n ? C2O_ENOSPC : 0;
    if (n > RAMFS_FILE_MAX - off) n = (size_t)(RAMFS_FILE_MAX - off);
    if (!n) return 0;
    size_t done = 0;
    int err = 0;
    while (done < n) {
        uint64_t at = off + done, pg = at / PAGE, within = at % PAGE;
        size_t chunk = (size_t)(PAGE - within);
        if (chunk > n - done) chunk = n - done;
        uint64_t *s = slot(f, pg, 1);
        if (!s) { err = C2O_ENOSPC; break; }
        if (!*s) {
            if (!(*s = new_page(&data_pages))) { err = C2O_ENOSPC; break; }
            f->pages++;
        }
        if ((err = io_in(io, done, (uint8_t *)pmm_va(*s) + within, chunk))) break;
        done += chunk;
    }
    if (done && off + done > f->size) f->size = off + done;   /* a write that stored nothing changes nothing */
    if (done) touch(f, T_CHANGED);
    return done ? (long)done : err;
}

static int r_truncate(struct vnode *v, uint64_t size) {
    struct rnode *f = R(v);
    if (size > RAMFS_FILE_MAX) return C2O_ENOSPC;
    if (size < f->size) {
        free_data(f, (size + PAGE - 1) / PAGE);
        uint64_t *s = size % PAGE ? slot(f, size / PAGE, 0) : 0;
        if (s && *s)                               /* later growth must read zeros */
            memset((uint8_t *)pmm_va(*s) + size % PAGE, 0, PAGE - size % PAGE);
    }
    if (size != f->size) touch(f, T_CHANGED);
    f->size = size;
    return 0;
}

static void r_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = (uint32_t)v->type;
    st->nlink = R(v)->linked;
    st->size = R(v)->size;
    st->ino = R(v)->ino;
}

static void r_statx(struct vnode *v, struct c2o_statx *st) {
    struct rnode *n = R(v);
    st->type = (uint32_t)v->type;
    st->mode = n->mode;
    st->uid = n->uid;
    st->gid = n->gid;
    st->nlink = n->linked;
    st->flags = n->flags;
    st->size = n->size;
    st->alloc = n->pages * PAGE;
    st->ino = n->ino;
    st->atime_ns = n->t[TA];
    st->mtime_ns = n->t[TM];
    st->ctime_ns = n->t[TC];
    st->btime_ns = n->t[TB];
}

static int r_setattr(struct vnode *v, const struct c2o_setattr *a) {
    struct rnode *n = R(v);
    int64_t t = now();
    if (a->mask & C2O_SET_MODE) n->mode = a->mode & 07777;
    if (a->mask & C2O_SET_UID) n->uid = a->uid;
    if (a->mask & C2O_SET_GID) n->gid = a->gid;
    if (a->mask & C2O_SET_FLAGS) n->flags = a->flags & C2O_ATTR_MASK;
    if (a->mask & C2O_SET_ATIME) n->t[TA] = a->atime_ns;
    if (a->mask & C2O_SET_ATIME_NOW) n->t[TA] = t;
    if (a->mask & C2O_SET_MTIME) n->t[TM] = a->mtime_ns;
    if (a->mask & C2O_SET_MTIME_NOW) n->t[TM] = t;
    if (a->mask & C2O_SET_BTIME) n->t[TB] = a->btime_ns;
    if (a->mask) n->t[TC] = t;
    return 0;
}

static long r_readlink(struct vnode *v, char *buf, size_t cap) {
    struct rnode *n = R(v);
    if (v->type != C2O_T_LINK) return C2O_EINVAL;
    memcpy(buf, n->target, n->size < cap ? n->size : cap);
    return (long)n->size;
}

static void r_statfs(struct vnode *v, struct c2o_statfs *st) {
    uint64_t q = quota_pages(), used = used_pages();
    st->total_bytes = q * PAGE;
    st->free_bytes = st->avail_bytes = (used < q ? q - used : 0) * PAGE;
    st->files = R(v)->fs->nodes;
    st->block_size = PAGE;
    st->name_max = C2O_NAME_MAX;
    st->flags = folds(R(v)) ? C2O_FS_FOLD : 0;
    st->kind = C2O_FSK_RAM;
}

static void r_release(struct vnode *v) {
    if (!R(v)->linked) free_node(R(v));
}

/* D6: an empty ramfs mount nobody uses goes away; anything else stays. */
static int r_unmount(struct vnode *root) {
    struct rnode *r = R(root);
    if (r->child || r->fs->nodes != 1 || r->v.refs != 1) return C2O_EBUSY;
    ramfs_free_empty(root);
    return 0;
}

static const struct vnode_ops ramfs_ops = {
    .lookup = r_lookup, .create = r_create, .remove = r_remove, .rename = r_rename, .readdir = r_readdir,
    .read = r_read, .write = r_write, .truncate = r_truncate, .stat = r_stat, .statx = r_statx,
    .setattr = r_setattr, .readlink = r_readlink, .statfs = r_statfs, .release = r_release, .unmount = r_unmount,
};

struct vnode *ramfs_new_flags(unsigned flags) {
    struct rfs *fs = kmalloc(sizeof *fs);
    struct rnode *root = kmalloc(sizeof *root);
    if (!fs || !root) {
        kfree(fs);
        kfree(root);
        return 0;
    }
    fs->flags = flags & RAMFS_FOLD;
    fs->nodes = 1;
    heap_bytes += node_bytes(0);
    root->v.ops = &ramfs_ops;
    root->v.type = C2O_T_DIR;
    root->v.refs = 1;
    root->fs = fs;
    root->ino = next_ino++;
    root->mode = 0755;
    root->linked = 1;                              /* never removed */
    touch(root, 0xf);
    return &root->v;
}

struct vnode *ramfs_new(void) { return ramfs_new_flags(0); }

void ramfs_free_empty(struct vnode *root) {
    struct rnode *r = R(root);
    if (!r || r->child || r->v.refs != 1) panic("ramfs_free_empty: %p isn't an empty, unused root", (void *)root);
    heap_give(node_bytes(0));
    kfree(r->fs);
    kfree(r);
}
