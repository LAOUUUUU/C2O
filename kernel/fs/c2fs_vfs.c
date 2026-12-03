/* c2fs under the VFS, read-only (disk lane D4, decision 027): a volume on
 * a block device, read through the buffer cache, mounted at a path. The
 * reader is c2fs_read.c; writing comes with D5. Files are read without
 * the VFS lock (the cache has its own); everything else runs under it.
 * Our own code. */
#include "bcache.h"
#include "blk.h"
#include "c2fs.h"
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "vfs.h"

struct c2mount {
    struct c2fs fs;
    struct bcache *cache;
    struct blkdev *dev;
};

struct c2node {
    struct vnode v;               /* first */
    struct c2mount *m;
    struct c2fs_inode in;
    struct kmutex lock;           /* the listing cursor */
    struct c2fs_cursor cur;
    uint64_t next_index;          /* the index cur gives next */
};

static struct c2node *N(struct vnode *v) { return (struct c2node *)v; }

/* ---- blocks through the cache ---- */
static int io_get(void *ctx, uint64_t blk, const uint8_t **data, void **hold, uint32_t **mark) {
    struct c2mount *m = ctx;
    struct bbuf *b;
    int r = bc_get(m->cache, blk, 1, &b);
    if (r) return r;
    *data = b->data;
    *hold = b;
    *mark = &b->mark;
    return 0;
}
static void io_put(void *ctx, void *hold) { bc_put(((struct c2mount *)ctx)->cache, hold); }

static const struct vnode_ops file_ops, other_ops;

static struct vnode *node_new(struct c2mount *m, const struct c2fs_inode *in) {
    struct c2node *n = kmalloc(sizeof *n);
    if (!n) return 0;
    memset(n, 0, sizeof *n);
    n->v.ops = in->type == C2O_T_FILE ? &file_ops : &other_ops;
    n->v.refs = 1;
    n->v.type = in->type;
    n->m = m;
    n->in = *in;
    n->lock = (struct kmutex)KMUTEX_INIT("c2node");
    return &n->v;
}

static int c_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    struct c2node *d = N(dir);
    uint64_t ino;
    uint16_t type;
    int r = c2fs_lookup(&d->m->fs, &d->in, name, len, &ino, &type);
    if (r) return r;
    struct c2fs_inode in;
    if ((r = c2fs_iget(&d->m->fs, ino, &in))) return r == C2O_ENOENT ? C2O_EIO : r;   /* an entry to a free inode */
    if (in.type != type) return C2O_EIO;
    *out = node_new(d->m, &in);
    return *out ? 0 : C2O_ENOMEM;
}

/* The VFS asks by index; the cursor follows one pass and starts again for any other index. */
static int c_readdir(struct vnode *dir, uint64_t index, struct c2o_dirent *out) {
    struct c2node *d = N(dir);
    kmutex_lock(&d->lock);
    if (index == 0 || index != d->next_index) {
        memset(&d->cur, 0, sizeof d->cur);
        d->next_index = 0;
    }
    int r = 0;
    char name[C2FS_NAME_MAX + 1];
    uint16_t nl, type;
    uint64_t ino;
    while (d->next_index <= index) {
        r = c2fs_next(&d->m->fs, &d->in, &d->cur, name, &nl, &ino, &type);
        if (r != 1) break;
        if (d->next_index++ == index) {
            out->type = type;
            out->name_len = nl;
            out->size = 0;
            memcpy(out->name, name, (size_t)nl + 1);
            break;
        }
    }
    kmutex_unlock(&d->lock);
    return r;
}

static int to_io(void *cctx, uint64_t at, const void *src, size_t n) { return io_out(cctx, at, src, n); }

static long c_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    struct c2node *f = N(v);
    return c2fs_read(&f->m->fs, &f->in, off, n, to_io, (void *)io);
}

static void c_statx(struct vnode *v, struct c2o_statx *st) {
    const struct c2fs_inode *in = &N(v)->in;
    st->type = in->type;
    st->mode = in->mode;
    st->uid = in->uid;
    st->gid = in->gid;
    st->nlink = in->nlink;
    st->flags = in->flags & C2O_ATTR_MASK;
    st->size = in->size;
    st->alloc = in->blocks * C2FS_BS;
    st->ino = in->ino;
    st->atime_ns = in->atime, st->mtime_ns = in->mtime, st->ctime_ns = in->ctime, st->btime_ns = in->btime;
}

static void c_stat(struct vnode *v, struct c2o_stat *st) {
    const struct c2fs_inode *in = &N(v)->in;
    st->type = in->type;
    st->nlink = in->nlink;
    st->size = in->size;
    st->ino = in->ino;
}

static long c_readlink(struct vnode *v, char *buf, size_t cap) {
    struct c2node *l = N(v);
    return c2fs_readlink(&l->m->fs, &l->in, buf, cap);
}

static void c_statfs(struct vnode *v, struct c2o_statfs *st) {
    struct c2mount *m = N(v)->m;
    uint64_t fb = 0, fi = 0;
    if (c2fs_counts(&m->fs, &fb, &fi)) fb = fi = 0;            /* a bad descriptor: say nothing is free */
    if (fb > m->fs.sb.blocks) fb = m->fs.sb.blocks;            /* counts the volume can't hold */
    if (fi > m->fs.sb.inodes) fi = m->fs.sb.inodes;
    st->total_bytes = m->fs.sb.blocks * C2FS_BS;
    st->free_bytes = st->avail_bytes = fb * C2FS_BS;
    st->files = m->fs.sb.inodes - fi;
    st->block_size = C2FS_BS;
    st->name_max = C2FS_NAME_MAX;
    st->flags = C2O_FS_RDONLY;
    struct c2fs_inode root;
    if (!c2fs_iget(&m->fs, C2FS_ROOT, &root) && (root.flags & C2FS_F_FOLD)) st->flags |= C2O_FS_FOLD;
    st->kind = C2O_FSK_C2FS;
}

static void c_release(struct vnode *v) { kfree(v); }

static const struct vnode_ops file_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_POSITIONED,
    .read = c_read, .stat = c_stat, .statx = c_statx, .statfs = c_statfs, .release = c_release,
};

static const struct vnode_ops other_ops = {
    .lookup = c_lookup, .readdir = c_readdir, .stat = c_stat, .statx = c_statx, .readlink = c_readlink,
    .statfs = c_statfs, .release = c_release,
};

int c2fs_mount_ro(struct blkdev *d, const char *path) {
    struct c2mount *m = kmalloc(sizeof *m);
    if (!m) return C2O_ENOMEM;
    memset(m, 0, sizeof *m);
    m->dev = d;
    if (!(m->cache = bcache_open(d, 0))) {
        kfree(m);
        return C2O_ENOMEM;
    }
    struct c2fs_io io = { m, io_get, io_put };
    int r = c2fs_open(&m->fs, io, d->sectors / (C2FS_BS / 512));
    struct c2fs_inode root;
    if (!r) r = c2fs_iget(&m->fs, C2FS_ROOT, &root);
    if (!r && root.type != C2O_T_DIR) r = C2O_EIO;
    struct vnode *rv = r ? 0 : node_new(m, &root);
    if (!r && !rv) r = C2O_ENOMEM;
    if (!r) {
        int made = vfs_mkdir("/", path, strlen(path));
        r = made == 0 || made == C2O_EEXIST ? vfs_mount(path, rv) : made;
        if (r && made == 0) vfs_unlink("/", path, strlen(path));   /* we made it: take it away again */
        if (r) kfree(rv);
    }
    if (r) {
        bcache_close(m->cache);
        kfree(m);
        return r;
    }
    char label[33];                                            /* the volume's words on the console: printable only */
    for (int i = 0; i < 33; i++) {
        char c = m->fs.sb.label[i];
        label[i] = !c ? 0 : c < 0x20 || c > 0x7e || c == '"' ? '?' : c;
        if (!c) break;
    }
    label[32] = 0;
    kprintf("c2o: c2fs: %s is /dev/%s, read-only (\"%s\", %lu MiB, %u group%s%s)\n", path, d->name, label,
            (unsigned long)(m->fs.sb.blocks / 256), m->fs.sb.groups, m->fs.sb.groups == 1 ? "" : "s",
            m->fs.used_backup ? ", from the backup superblock" : "");
    return 0;
}
