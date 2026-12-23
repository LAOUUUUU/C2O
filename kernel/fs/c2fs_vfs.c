/* c2fs under the VFS (disk lane D4 read-only, D5 read-write; decision
 * 027): a volume on a block device, through the buffer cache, mounted at
 * a path. Read-only volumes use the reader (c2fs_read.c) alone; read-write
 * ones the writer (c2fs_write.c, c2fs_journal.c), one call at a time under
 * the volume's lock, a commit thread making changes durable every few
 * seconds, and a clean shutdown at power-off.
 *
 * Locks: vfs_lock (when the VFS holds it) before the volume's lock, then
 * the cache's. File data moves through a kernel buffer: a program's
 * memory is only touched without the volume's lock (a page of it could
 * be a mapping of a c2fs file, whose fault would read the volume).
 * Our own code. */
#include "bcache.h"
#include "blk.h"
#include "c2fs.h"
#include "c2fs_rw.h"
#include "c2o_abi.h"
#include "clock.h"
#include "kernel.h"
#include "kfmt.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "thread.h"
#include "vfs.h"

#define COMMIT_MS 5000
#define BOUNCE (64 * 1024)

struct c2mount {
    struct c2fs fs;               /* read-only volumes */
    struct c2w *w;                /* read-write volumes */
    struct bcache *cache;
    struct blkdev *dev;
    struct kmutex lock;           /* read-write: every call into the writer */
    struct c2mount *next;         /* read-write volumes, for power-off */
    char *path;                   /* where it is mounted (messages) */
    uint64_t nodes;               /* D6: vnodes alive (atomic); 1 = the root alone */
    struct thread *commit;        /* read-write: the commit thread */
    volatile int stop;            /* D6: the commit thread ends */
};

static struct c2mount *rw_mounts;
static struct kmutex rw_list = KMUTEX_INIT("c2fs mounts");

struct c2node {
    struct vnode v;               /* first */
    struct c2mount *m;
    struct c2fs_inode in;         /* read-only */
    struct c2ino *ip;             /* read-write */
    struct kmutex lock;           /* the listing cursor */
    struct c2fs_cursor cur;
    uint64_t next_index;          /* the index cur gives next */
};

static struct c2node *N(struct vnode *v) { return (struct c2node *)v; }
static const struct c2fs_inode *IN(const struct c2node *n) { return n->ip ? &n->ip->in : &n->in; }
static struct c2fs *FS(struct c2mount *m) { return m->w ? c2w_fs(m->w) : &m->fs; }
static void mlock(struct c2mount *m) {
    if (m->w) kmutex_lock(&m->lock);
}
static void munlock(struct c2mount *m) {
    if (m->w) kmutex_unlock(&m->lock);
}

/* ---- blocks through the cache (read-only volumes) ---- */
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

/* ---- the writer's memory and clock ---- */
static void *k_alloc(void *c, size_t n) {
    (void)c;
    void *p = kmalloc(n);
    if (p) memset(p, 0, n);
    return p;
}
static void k_free(void *c, void *p) {
    (void)c;
    kfree(p);
}
static int64_t k_now(void *c) {
    (void)c;
    return clock_file_ns();
}

static const struct vnode_ops file_ops, other_ops, ro_file_ops, ro_other_ops;

static struct vnode *node_new(struct c2mount *m, const struct c2fs_inode *in, struct c2ino *ip) {
    struct c2node *n = kmalloc(sizeof *n);
    if (!n) return 0;
    memset(n, 0, sizeof *n);
    int file = in->type == C2O_T_FILE;
    n->v.ops = m->w ? (file ? &file_ops : &other_ops) : (file ? &ro_file_ops : &ro_other_ops);
    n->v.refs = 1;
    n->v.type = in->type;
    n->m = m;
    n->ip = ip;
    if (!ip) n->in = *in;
    n->lock = (struct kmutex)KMUTEX_INIT("c2node");
    __atomic_add_fetch(&m->nodes, 1, __ATOMIC_RELAXED);
    return &n->v;
}

static int c_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    struct c2node *d = N(dir);
    struct c2mount *m = d->m;
    uint64_t ino;
    uint16_t type;
    mlock(m);
    int r = c2fs_lookup(FS(m), IN(d), name, len, &ino, &type);
    struct c2fs_inode in;
    struct c2ino *ip = 0;
    if (!r) {
        if (m->w) r = c2w_iget(m->w, ino, &ip);
        else r = c2fs_iget(&m->fs, ino, &in);
        if (r == C2O_ENOENT) r = C2O_EIO;                     /* an entry to a free inode */
    }
    if (!r && (ip ? ip->in.type : in.type) != type) r = C2O_EIO;
    if (!r && !(*out = node_new(m, ip ? &ip->in : &in, ip))) r = C2O_ENOMEM;
    if (r && ip) c2w_iput(m->w, ip);
    munlock(m);
    return r;
}

static int c_create(struct vnode *dir, const char *name, size_t len, const struct vnode_new *nw, struct vnode **out) {
    struct c2node *d = N(dir);
    struct c2mount *m = d->m;
    struct c2w_new n = { (uint16_t)nw->type, (uint16_t)(nw->mode & 07777), nw->uid, nw->gid, nw->target,
                         nw->target_len };
    struct c2ino *ip;
    mlock(m);
    int r = c2w_create(m->w, d->ip, name, len, &n, &ip);
    if (!r && !(*out = node_new(m, &ip->in, ip))) {
        c2w_iput(m->w, ip);
        r = C2O_ENOMEM;                                       /* made, but no vnode: the name stays */
    }
    munlock(m);
    return r;
}

static int c_remove(struct vnode *dir, const char *name, size_t len) {
    struct c2mount *m = N(dir)->m;
    mlock(m);
    int r = c2w_remove(m->w, N(dir)->ip, name, len);
    munlock(m);
    return r;
}

static int c_rename(struct vnode *od, const char *on, size_t ol, struct vnode *nd, const char *nn, size_t nl,
                    unsigned flags) {
    struct c2mount *m = N(od)->m;
    if (nd->ops != &other_ops || N(nd)->m != m) return C2O_EXDEV;
    mlock(m);
    int r = c2w_rename(m->w, N(od)->ip, on, ol, N(nd)->ip, nn, nl, flags);
    munlock(m);
    return r;
}

static int c_link(struct vnode *dir, const char *name, size_t len, struct vnode *target) {
    struct c2mount *m = N(dir)->m;
    if ((target->ops != &file_ops && target->ops != &other_ops) || N(target)->m != m) return C2O_EXDEV;
    mlock(m);
    int r = c2w_link(m->w, N(dir)->ip, name, len, N(target)->ip);
    munlock(m);
    return r;
}

/* A listed entry's size, as stat would give it (the entry itself holds
 * none). Under the volume's lock. 0 for a directory (its inode counts
 * entries), and for an inode that can't be read or isn't what the entry
 * says, so that one damaged file doesn't end the listing. */
static uint64_t entry_size(struct c2mount *m, uint64_t ino, uint16_t type) {
    struct c2fs_inode in;
    if (type == C2O_T_DIR) return 0;
    int r = m->w ? c2w_peek(m->w, ino, &in) : c2fs_iget(&m->fs, ino, &in);
    return !r && in.type == type ? in.size : 0;
}

/* The VFS asks by index; the cursor follows one pass and starts again for
 * any other index. A position is a key, so changes between calls are fine. */
static int c_readdir(struct vnode *dir, uint64_t index, struct c2o_dirent *out) {
    struct c2node *d = N(dir);
    kmutex_lock(&d->lock);
    mlock(d->m);
    if (index == 0 || index != d->next_index) {
        memset(&d->cur, 0, sizeof d->cur);
        d->next_index = 0;
    }
    int r = 0;
    char name[C2FS_NAME_MAX + 1];
    uint16_t nl, type;
    uint64_t ino;
    while (d->next_index <= index) {
        r = c2fs_next(FS(d->m), IN(d), &d->cur, name, &nl, &ino, &type);
        if (r != 1) break;
        if (d->next_index++ == index) {
            out->type = type;
            out->name_len = nl;
            out->size = entry_size(d->m, ino, type);
            memcpy(out->name, name, (size_t)nl + 1);
            break;
        }
    }
    munlock(d->m);
    kmutex_unlock(&d->lock);
    return r;
}

static int to_io(void *cctx, uint64_t at, const void *src, size_t n) { return io_out(cctx, at, src, n); }
static int to_mem(void *cctx, uint64_t at, const void *src, size_t n) {
    memcpy((uint8_t *)cctx + at, src, n);
    return 0;
}
static int from_mem(void *cctx, uint64_t at, void *dst, size_t n) {
    memcpy(dst, (const uint8_t *)cctx + at, n);
    return 0;
}

static long c_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    struct c2node *f = N(v);
    struct c2mount *m = f->m;
    if (!m->w) return c2fs_read(&m->fs, &f->in, off, n, to_io, (void *)io);
    uint8_t *b = kmalloc(BOUNCE);
    if (!b) return C2O_ENOMEM;
    size_t done = 0;
    long r = 0;
    while (done < n) {
        size_t c = n - done < BOUNCE ? n - done : BOUNCE;
        mlock(m);
        r = c2fs_read(FS(m), IN(f), off + done, c, to_mem, b);
        munlock(m);
        if (r <= 0) break;
        if (io_out(io, done, b, (size_t)r)) {
            r = C2O_EFAULT;
            break;
        }
        done += (size_t)r;
        if ((size_t)r < c) break;
    }
    kfree(b);
    return done ? (long)done : r;
}

static long c_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    struct c2node *f = N(v);
    struct c2mount *m = f->m;
    uint8_t *b = kmalloc(BOUNCE);
    if (!b) return C2O_ENOMEM;
    size_t done = 0;
    long r = 0;
    while (done < n) {
        size_t c = n - done < BOUNCE ? n - done : BOUNCE;
        if (io_in(io, done, b, c)) {
            r = C2O_EFAULT;
            break;
        }
        mlock(m);
        r = c2w_write(m->w, f->ip, off + done, c, from_mem, b);
        munlock(m);
        if (r <= 0) break;
        done += (size_t)r;
        if ((size_t)r < c) break;
    }
    kfree(b);
    return done ? (long)done : r;
}

static int c_truncate(struct vnode *v, uint64_t size) {
    struct c2mount *m = N(v)->m;
    mlock(m);
    int r = c2w_truncate(m->w, N(v)->ip, size);
    munlock(m);
    return r;
}

static int c_size(struct vnode *v, uint64_t *out) {
    struct c2mount *m = N(v)->m;
    mlock(m);
    *out = IN(N(v))->size;
    munlock(m);
    return 0;
}

static void c_statx(struct vnode *v, struct c2o_statx *st) {
    struct c2mount *m = N(v)->m;
    mlock(m);
    const struct c2fs_inode *in = IN(N(v));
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
    munlock(m);
}

static void c_stat(struct vnode *v, struct c2o_stat *st) {
    struct c2mount *m = N(v)->m;
    mlock(m);
    const struct c2fs_inode *in = IN(N(v));
    st->type = in->type;
    st->nlink = in->nlink;
    st->size = in->size;
    st->ino = in->ino;
    munlock(m);
}

static int c_setattr(struct vnode *v, const struct c2o_setattr *a) {
    struct c2mount *m = N(v)->m;
    struct c2w_attr w = { a->mask, a->mode, a->uid, a->gid, a->flags, a->atime_ns, a->mtime_ns, a->btime_ns };
    mlock(m);
    int r = c2w_setattr(m->w, N(v)->ip, &w);
    munlock(m);
    return r;
}

static long c_readlink(struct vnode *v, char *buf, size_t cap) {
    struct c2node *l = N(v);
    mlock(l->m);
    long r = c2fs_readlink(FS(l->m), IN(l), buf, cap);
    munlock(l->m);
    return r;
}

static void c_statfs(struct vnode *v, struct c2o_statfs *st) {
    struct c2mount *m = N(v)->m;
    struct c2fs *fs = FS(m);
    uint64_t fb = 0, fi = 0;
    mlock(m);
    if (m->w) c2w_counts(m->w, &fb, &fi);
    else if (c2fs_counts(fs, &fb, &fi)) fb = fi = 0;           /* a bad descriptor: say nothing is free */
    if (fb > fs->sb.blocks) fb = fs->sb.blocks;                /* counts the volume can't hold */
    if (fi > fs->sb.inodes) fi = fs->sb.inodes;
    st->total_bytes = fs->sb.blocks * C2FS_BS;
    st->free_bytes = st->avail_bytes = fb * C2FS_BS;
    st->files = fs->sb.inodes - fi;
    st->block_size = C2FS_BS;
    st->name_max = C2FS_NAME_MAX;
    st->flags = !m->w || c2w_readonly(m->w) ? C2O_FS_RDONLY : 0;
    struct c2fs_inode root;
    if (!c2fs_iget(fs, C2FS_ROOT, &root) && (root.flags & C2FS_F_FOLD)) st->flags |= C2O_FS_FOLD;
    munlock(m);
    st->kind = C2O_FSK_C2FS;
}

static int c_fsync(struct vnode *v, unsigned flags) {
    (void)flags;
    struct c2mount *m = N(v)->m;
    if (!m->w) return 0;
    mlock(m);
    int r = c2w_fsync(m->w);
    munlock(m);
    return r;
}

static void c_release(struct vnode *v) {
    struct c2node *n = N(v);
    if (n->ip) {
        mlock(n->m);
        c2w_iput(n->m->w, n->ip);                              /* the last one frees a file with no names */
        munlock(n->m);
    }
    __atomic_sub_fetch(&n->m->nodes, 1, __ATOMIC_RELAXED);
    kfree(v);
}
static int c_unmount(struct vnode *root);

/* Read-only volumes: files read without any lock but the cache's. */
static const struct vnode_ops ro_file_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_POSITIONED,
    .read = c_read, .stat = c_stat, .statx = c_statx, .statfs = c_statfs, .release = c_release,
    .fsync = c_fsync,
};
static const struct vnode_ops ro_other_ops = {
    .lookup = c_lookup, .readdir = c_readdir, .stat = c_stat, .statx = c_statx, .readlink = c_readlink,
    .statfs = c_statfs, .release = c_release, .fsync = c_fsync, .unmount = c_unmount,
};
static const struct vnode_ops file_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_POSITIONED,
    .read = c_read, .write = c_write, .truncate = c_truncate, .size = c_size, .stat = c_stat, .statx = c_statx,
    .setattr = c_setattr, .statfs = c_statfs, .release = c_release, .fsync = c_fsync,
};
static const struct vnode_ops other_ops = {
    .lookup = c_lookup, .create = c_create, .remove = c_remove, .rename = c_rename, .link = c_link,
    .readdir = c_readdir, .stat = c_stat, .statx = c_statx, .setattr = c_setattr, .readlink = c_readlink,
    .statfs = c_statfs, .release = c_release, .fsync = c_fsync, .unmount = c_unmount,
};

/* ---- the commit thread ---- */
static int committer(void *arg) {
    struct c2mount *m = arg;
    while (!m->stop) {
        thread_sleep_intr(COMMIT_MS);                          /* an unmount interrupts it */
        if (m->stop) break;
        kmutex_lock(&m->lock);
        if (!c2w_readonly(m->w) && c2w_commit(m->w))
            kprintf("c2o: c2fs: /dev/%s: a commit failed: read-only now\n", m->dev->name);
        kmutex_unlock(&m->lock);
    }
    return 0;
}

void c2fs_power_off(void) {
    kmutex_lock(&rw_list);
    for (struct c2mount *m = rw_mounts; m; m = m->next) {
        kmutex_lock(&m->lock);
        if (!c2w_readonly(m->w)) {
            int r = c2w_shutdown(m->w);
            kprintf("c2o: c2fs: /dev/%s %s\n", m->dev->name, r ? "failed to close cleanly" : "closed cleanly");
        }
        kmutex_unlock(&m->lock);
    }
    kmutex_unlock(&rw_list);
}

int c2fs_check(const char *path, char *msgs, size_t cap) {
    (void)path;
    int problems = -1;
    kmutex_lock(&rw_list);
    for (struct c2mount *m = rw_mounts; m; m = m->next) {
        kmutex_lock(&m->lock);
        if (!c2w_readonly(m->w)) c2w_checkpoint(m->w);          /* the busy set's memory back too */
        problems = c2fs_fsck(c2w_fs(m->w), kmalloc, kfree, msgs, cap);
        kmutex_unlock(&m->lock);
        break;                                                 /* the first (tests mount one) */
    }
    kmutex_unlock(&rw_list);
    return problems;
}

/* ---- mounting ---- */
static void stop_commit(struct c2mount *m);
static void mount_line(struct c2mount *m, struct blkdev *d, const char *path, int rw, char *out, size_t cap);

int c2fs_mount(struct blkdev *d, const char *path, unsigned flags) {
    struct c2mount *m = kmalloc(sizeof *m);
    if (!m) return C2O_ENOMEM;
    memset(m, 0, sizeof *m);
    m->dev = d;
    m->lock = (struct kmutex)KMUTEX_INIT("c2fs volume");
    size_t pl = strlen(path);
    if (!(m->path = kmalloc(pl + 1))) {
        kfree(m);
        return C2O_ENOMEM;
    }
    memcpy(m->path, path, pl + 1);
    int claim = blk_claim(d);                                  /* one file system per device (D6) */
    if (claim) {
        kfree(m->path);
        kfree(m);
        return claim;
    }
    int rw = !(flags & C2FS_MOUNT_RO) && !d->ro;
    uint32_t nbuf = bcache_default_bufs();
    if (rw && nbuf < 512) nbuf = 512;                          /* room for the largest transaction, pinned */
    if (!(m->cache = bcache_open(d, nbuf))) {
        blk_unclaim(d);
        kfree(m->path);
        kfree(m);
        return C2O_ENOMEM;
    }
    uint64_t nblocks = d->sectors / (C2FS_BS / 512);
    int r;
    struct c2fs_inode root;
    struct c2ino *rip = 0;
    if (rw) {
        struct c2w_env env = { 0, k_alloc, k_free, k_now, 0 };
        r = c2w_mount(&m->w, m->cache, nblocks, env, 0);
        if (!r) r = c2w_iget(m->w, C2FS_ROOT, &rip);
        if (!r) root = rip->in;
    } else {
        r = c2fs_open(&m->fs, (struct c2fs_io){ m, io_get, io_put }, nblocks);
        if (!r) r = c2fs_iget(&m->fs, C2FS_ROOT, &root);
    }
    if (!r && root.type != C2O_T_DIR) r = C2O_EIO;
    struct vnode *rv = r ? 0 : node_new(m, &root, rip);
    if (!r && !rv) r = C2O_ENOMEM;
    /* Everything the volume needs is in place before vfs_mount_src makes it
     * visible: from then on an umount may free m at any moment (review D6). */
    if (!r && rw) {
        kmutex_lock(&rw_list);
        m->next = rw_mounts;
        rw_mounts = m;
        kmutex_unlock(&rw_list);
        if (!(m->commit = thread_create("c2fs commit", committer, m, THREAD_ANY_CPU)))
            kprintf("c2o: c2fs: no commit thread: changes are durable at sync and power-off only\n");
    }
    char line[160];
    if (!r) mount_line(m, d, path, rw, line, sizeof line);
    if (!r) {
        char src[24] = "/dev/";
        memcpy(src + 5, d->name, strlen(d->name) + 1);
        int made = vfs_mkdir("/", path, strlen(path));
        r = made == 0 || made == C2O_EEXIST ? vfs_mount_src(path, rv, src) : made;
        if (r && made == 0) vfs_unlink("/", path, strlen(path));   /* we made it: take it away again */
        if (r) kfree(rv);
    }
    if (r) {
        if (m->w) stop_commit(m);
        if (rip) c2w_iput(m->w, rip);
        if (m->w) c2w_unmount(m->w);
        bcache_close(m->cache);
        blk_unclaim(d);
        kfree(m->path);
        kfree(m);
        return r;
    }
    kprintf("%s", line);                                       /* m may be gone already: only the copy */
    return 0;
}

/* The mount's console lines, made before it is visible. */
static void mount_line(struct c2mount *m, struct blkdev *d, const char *path, int rw, char *out, size_t cap) {
    struct c2fs *fs = FS(m);
    char label[33];                                            /* the volume's words on the console: printable only */
    for (int i = 0; i < 33; i++) {
        char c = fs->sb.label[i];
        label[i] = !c ? 0 : c < 0x20 || c > 0x7e || c == '"' ? '?' : c;
        if (!c) break;
    }
    label[32] = 0;
    struct c2w_stats st = { 0 };
    if (m->w) c2w_stats(m->w, &st);
    if (st.replayed || st.orphans_done)                         /* before the mount line, as it always came */
        kprintf("c2o: c2fs: /dev/%s: %lu transaction%s replayed, %lu orphan%s finished\n", d->name,
                (unsigned long)st.replayed, st.replayed == 1 ? "" : "s", (unsigned long)st.orphans_done,
                st.orphans_done == 1 ? "" : "s");
    ksnprintf(out, cap, "c2o: c2fs: %s is /dev/%s, %s (\"%s\", %lu MiB, %u group%s%s)\n", path, d->name,
              !rw ? "read-only" : c2w_readonly(m->w) ? "read-only after a failed check" : "read-write", label,
              (unsigned long)(fs->sb.blocks / 256), fs->sb.groups, fs->sb.groups == 1 ? "" : "s",
              fs->used_backup ? ", from the backup superblock" : "");
}

int c2fs_mount_ro(struct blkdev *d, const char *path) { return c2fs_mount(d, path, C2FS_MOUNT_RO); }

/* Out of power-off's sight, the commit thread stopped and joined. */
static void stop_commit(struct c2mount *m) {
    kmutex_lock(&rw_list);
    for (struct c2mount **p = &rw_mounts; *p; p = &(*p)->next)
        if (*p == m) {
            *p = m->next;
            break;
        }
    kmutex_unlock(&rw_list);
    if (m->commit) {
        m->stop = 1;
        thread_interrupt(m->commit);
        thread_join(m->commit, 0);
        m->commit = 0;
    }
}

/* D6, under vfs_lock (the VFS checked nobody holds the root): close the
 * volume, or C2O_EBUSY if any other vnode of it is alive (an open file, a
 * cwd's lookup in flight). */
static int c_unmount(struct vnode *root) {
    struct c2node *rn = N(root);
    struct c2mount *m = rn->m;
    if (__atomic_load_n(&m->nodes, __ATOMIC_RELAXED) != 1) return C2O_EBUSY;
    int r = 0;
    if (m->w) {
        stop_commit(m);
        kmutex_lock(&m->lock);
        c2w_iput(m->w, rn->ip);
        int failed = c2w_failed(m->w);
        r = c2w_unmount(m->w);                                 /* a checkpoint, CLEAN, both superblocks */
        if (failed && !r) r = C2O_EIO;
        if (r == C2O_EBUSY) r = C2O_EIO;                       /* the volume is gone: EBUSY would tell the VFS "nothing done" */
        kmutex_unlock(&m->lock);
    }
    kfree(rn);
    bcache_close(m->cache);
    blk_unclaim(m->dev);
    kprintf("c2o: c2fs: %s unmounted (/dev/%s %s)\n", m->path, m->dev->name,
            !m->w ? "was read-only" : r ? "failed to close cleanly" : "closed cleanly");
    kfree(m->path);
    kfree(m);
    return r;
}
