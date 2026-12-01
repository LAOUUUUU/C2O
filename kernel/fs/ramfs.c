/* The RAM file system (K6). Our own code. Directories keep their entries
 * in a list (in creation order); a file's data is an array of physical
 * pages, 0 for a hole (reads as zeros). Everything here runs under
 * vfs_lock (vfs.h).
 *
 * A node lives while it is in a directory (linked) or someone holds a
 * reference: a file unlinked while open keeps its data until the last
 * close. */
#include "c2o_abi.h"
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
#define RAMFS_FILE_MAX (64ull << 20)    /* bytes per file */
/* All ramfs data together may take at most half of RAM, so files can't
 * starve processes, stacks and the heap. */
static uint64_t quota_pages(void) { return pmm_total_pages() / 2; }

struct rnode {
    struct vnode v;                     /* first: a vnode pointer is an rnode pointer */
    struct rnode *child, *next;         /* directory entries */
    uint64_t ino, size;
    uint64_t *pages;                    /* file data, cap entries */
    uint32_t cap;
    uint8_t linked;
    uint8_t nlen;
    char name[C2O_NAME_MAX + 1];
};

static const struct vnode_ops ramfs_ops;
static uint64_t next_ino = 1, data_pages;

uint64_t ramfs_data_pages(void) { return data_pages; }

static struct rnode *R(struct vnode *v) { return (struct rnode *)v; }

static struct rnode *new_node(int type) {
    struct rnode *n = kmalloc(sizeof *n);
    if (!n) return 0;
    n->v.ops = &ramfs_ops;
    n->v.type = type;
    n->v.refs = 1;
    n->ino = next_ino++;
    return n;
}

static void free_data(struct rnode *n, uint64_t from_page) {
    for (uint64_t i = from_page; i < n->cap; i++)
        if (n->pages[i]) {
            if (pmm_free(n->pages[i], 0)) panic("ramfs: data page %p wasn't allocated", (void *)n->pages[i]);
            n->pages[i] = 0;
            data_pages--;
        }
}

static void free_node(struct rnode *n) {
    if (n->pages) {
        free_data(n, 0);
        kfree(n->pages);
    }
    kfree(n);
}

static struct rnode *find(struct rnode *dir, const char *name, size_t len, struct rnode ***link) {
    struct rnode **pp = &dir->child;
    for (; *pp; pp = &(*pp)->next)
        if ((*pp)->nlen == len && !memcmp((*pp)->name, name, len)) break;
    if (link) *link = pp;
    return *pp;
}

static int r_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    struct rnode *n = find(R(dir), name, len, 0);
    if (!n) return C2O_ENOENT;
    vnode_get(&n->v);
    *out = &n->v;
    return 0;
}

static int r_create(struct vnode *dir, const char *name, size_t len, int type, struct vnode **out) {
    if (!R(dir)->linked) return C2O_ENOENT;        /* removed while we held it */
    if (len == 0 || len > C2O_NAME_MAX) return C2O_ENAMETOOLONG;
    if (type != C2O_T_FILE && type != C2O_T_DIR) return C2O_EINVAL;
    struct rnode **link;
    if (find(R(dir), name, len, &link)) return C2O_EEXIST;
    struct rnode *n = new_node(type);
    if (!n) return C2O_ENOSPC;
    memcpy(n->name, name, len);
    n->nlen = (uint8_t)len;
    n->linked = 1;
    *link = n;                                     /* at the end: creation order */
    *out = &n->v;
    return 0;
}

static int r_remove(struct vnode *dir, const char *name, size_t len) {
    struct rnode **link;
    struct rnode *n = find(R(dir), name, len, &link);
    if (!n) return C2O_ENOENT;
    if (n->v.type == C2O_T_DIR && n->child) return C2O_ENOTEMPTY;
    *link = n->next;
    n->next = 0;
    n->linked = 0;
    if (!n->v.refs) free_node(n);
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
        int r = pg < f->cap && f->pages[pg]
                    ? io_out(io, done, (const uint8_t *)pmm_va(f->pages[pg]) + within, chunk)
                    : io_zero(io, done, chunk);
        if (r) return done ? (long)done : r;
        done += chunk;
    }
    return (long)done;
}

/* Make room for page index pg in the page array. */
static int grow(struct rnode *f, uint64_t pg) {
    if (pg < f->cap) return 0;
    uint32_t cap = f->cap ? f->cap : 4;
    while (cap <= pg) cap *= 2;
    uint64_t *p = kmalloc(cap * sizeof *p);
    if (!p) return C2O_ENOSPC;
    if (f->pages) {
        memcpy(p, f->pages, f->cap * sizeof *p);
        kfree(f->pages);
    }
    f->pages = p;
    f->cap = cap;
    return 0;
}

static long r_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    struct rnode *f = R(v);
    if (off >= RAMFS_FILE_MAX) return n ? C2O_ENOSPC : 0;
    if (n > RAMFS_FILE_MAX - off) n = (size_t)(RAMFS_FILE_MAX - off);
    if (!n) return 0;
    if (grow(f, (off + n - 1) / PAGE)) return C2O_ENOSPC;
    size_t done = 0;
    int err = 0;
    while (done < n) {
        uint64_t at = off + done, pg = at / PAGE, within = at % PAGE;
        size_t chunk = (size_t)(PAGE - within);
        if (chunk > n - done) chunk = n - done;
        if (!f->pages[pg]) {
            uint64_t pa = data_pages < quota_pages() ? pmm_alloc(0) : 0;
            if (!pa) { err = C2O_ENOSPC; break; }
            memset(pmm_va(pa), 0, PAGE);
            f->pages[pg] = pa;
            data_pages++;
        }
        if ((err = io_in(io, done, (uint8_t *)pmm_va(f->pages[pg]) + within, chunk))) break;
        done += chunk;
    }
    if (off + done > f->size) f->size = off + done;
    return done ? (long)done : err;
}

static int r_truncate(struct vnode *v, uint64_t size) {
    struct rnode *f = R(v);
    if (size > RAMFS_FILE_MAX) return C2O_ENOSPC;
    if (size < f->size && f->pages) {
        free_data(f, (size + PAGE - 1) / PAGE);
        uint64_t pg = size / PAGE;
        if (size % PAGE && pg < f->cap && f->pages[pg])   /* later growth must read zeros */
            memset((uint8_t *)pmm_va(f->pages[pg]) + size % PAGE, 0, PAGE - size % PAGE);
    }
    f->size = size;
    return 0;
}

static void r_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = (uint32_t)v->type;
    st->nlink = R(v)->linked;
    st->size = R(v)->size;
    st->ino = R(v)->ino;
}

static void r_release(struct vnode *v) {
    if (!R(v)->linked) free_node(R(v));
}

static const struct vnode_ops ramfs_ops = {
    .lookup = r_lookup, .create = r_create, .remove = r_remove, .readdir = r_readdir,
    .read = r_read, .write = r_write, .truncate = r_truncate, .stat = r_stat, .release = r_release,
};

struct vnode *ramfs_new(void) {
    struct rnode *root = new_node(C2O_T_DIR);
    if (!root) return 0;
    root->linked = 1;                              /* never removed */
    return &root->v;
}
