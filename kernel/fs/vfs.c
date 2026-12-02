/* The virtual file system (vfs.h). Our own code; the vnode + mount table
 * shape is the classic one (Kleiman, "Vnodes: An Architecture for Multiple
 * File System Types in Sun UNIX", USENIX 1986), the details are ours. */
#include "c2o_abi.h"
#include "initfs.h"
#include "kmalloc.h"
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

struct mount {
    char path[C2O_PATH_MAX];
    size_t len;
    struct vnode *root;
};
static struct mount mounts[VFS_MOUNTS];
static int nmounts;

/* The mount with the longest path that is abs or a directory above it;
 * *rest is what's left of abs, without a leading '/'. */
static struct mount *mount_for(const char *abs, const char **rest) {
    struct mount *best = 0;
    for (int i = 0; i < nmounts; i++) {
        struct mount *m = &mounts[i];
        int match = m->len == 1 ||
                    (!strncmp(abs, m->path, m->len) && (abs[m->len] == 0 || abs[m->len] == '/'));
        if (match && (!best || m->len > best->len)) best = m;
    }
    if (best) {
        *rest = abs + (best->len == 1 ? 0 : best->len);
        while (**rest == '/') (*rest)++;
    }
    return best;
}

/* A mount point, or a directory with one somewhere below it. */
static int busy(const char *abs) {
    size_t n = strlen(abs);
    for (int i = 0; i < nmounts; i++)
        if (!strncmp(mounts[i].path, abs, n) && (mounts[i].path[n] == 0 || mounts[i].path[n] == '/' || n == 1))
            return 1;
    return 0;
}

/* abs (canonical) to a vnode with a reference. Locked. */
static int walk(const char *abs, struct vnode **out) {
    const char *rest;
    struct mount *m = mount_for(abs, &rest);
    if (!m) return C2O_ENOENT;
    struct vnode *v = m->root;
    vnode_get(v);
    while (*rest) {
        const char *c = rest;
        size_t l = 0;
        while (c[l] && c[l] != '/') l++;
        rest = c[l] ? c + l + 1 : c + l;
        if (v->type != C2O_T_DIR || !v->ops->lookup) {
            vnode_put(v);
            return C2O_ENOTDIR;
        }
        struct vnode *n;
        int r = v->ops->lookup(v, c, l, &n);
        vnode_put(v);
        if (r) return r;
        v = n;
    }
    *out = v;
    return 0;
}

/* The parent directory of abs (with a reference) and the last name. */
static int walk_parent(const char *abs, struct vnode **dir, const char **name, size_t *nlen) {
    char parent[C2O_PATH_MAX];
    int l = path_split(abs, parent, name);
    if (l < 0) return l;
    *nlen = (size_t)l;
    int r = walk(parent, dir);
    if (r) return r;
    if ((*dir)->type != C2O_T_DIR) {
        vnode_put(*dir);
        return C2O_ENOTDIR;
    }
    return 0;
}

int vfs_mount(const char *path, struct vnode *root) {
    int r = 0;
    LOCK();
    size_t n = strlen(path);
    if (nmounts == VFS_MOUNTS || n >= C2O_PATH_MAX || path[0] != '/') {
        r = nmounts == VFS_MOUNTS ? C2O_ENOMEM : C2O_EINVAL;
    } else if (!nmounts) {
        if (n != 1) r = C2O_ENOENT;            /* "/" comes first */
    } else {
        struct vnode *v;
        r = walk(path, &v);
        if (!r) {
            if (v->type != C2O_T_DIR) r = C2O_ENOTDIR;
            vnode_put(v);
        }
        for (int i = 0; !r && i < nmounts; i++)
            if (!strcmp(mounts[i].path, path)) r = C2O_EBUSY;
    }
    if (!r) {
        memcpy(mounts[nmounts].path, path, n + 1);
        mounts[nmounts].len = n;
        mounts[nmounts].root = root;
        nmounts++;
    }
    UNLOCK();
    return r;
}

/* ---- open files ---- */

#define OPEN_FLAGS (C2O_O_READ | C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL | C2O_O_TRUNC | C2O_O_APPEND)

int vfs_open(const char *cwd, const char *path, size_t len, unsigned flags, struct file **out) {
    if ((flags & ~OPEN_FLAGS) || !(flags & (C2O_O_READ | C2O_O_WRITE))) return C2O_EINVAL;
    if (((flags & C2O_O_TRUNC) && !(flags & C2O_O_WRITE)) || ((flags & C2O_O_EXCL) && !(flags & C2O_O_CREATE)))
        return C2O_EINVAL;
    char abs[C2O_PATH_MAX];
    int r = path_resolve(cwd, path, len, abs);
    if (r < 0) return r;
    struct file *f = kmalloc(sizeof *f);
    if (!f) return C2O_ENOMEM;
    struct vnode *v = 0;
    LOCK();
    r = walk(abs, &v);
    if (!r && (flags & C2O_O_EXCL)) r = C2O_EEXIST;
    else if (r == C2O_ENOENT && (flags & C2O_O_CREATE)) {
        struct vnode *dir;
        const char *name;
        size_t nlen;
        r = walk_parent(abs, &dir, &name, &nlen);
        if (!r) {
            r = dir->ops->create ? dir->ops->create(dir, name, nlen, C2O_T_FILE, &v) : C2O_EROFS;
            vnode_put(dir);
        }
    }
    if (!r && v->type == C2O_T_DIR && (flags & C2O_O_WRITE)) r = C2O_EISDIR;
    if (!r && v->type == C2O_T_FILE && (flags & C2O_O_TRUNC))
        r = v->ops->truncate ? v->ops->truncate(v, 0) : C2O_EROFS;
    if (r && v) {
        vnode_put(v);
        v = 0;
    }
    if (!r) {
        f->refs = 1;
        f->flags = flags & (C2O_O_READ | C2O_O_WRITE | C2O_O_APPEND);
        f->off = 0;
        f->v = v;
    }
    UNLOCK();
    if (r) {
        kfree(f);
        return r;
    }
    *out = f;
    return 0;
}

void vfs_close(struct file *f) {
    LOCK();
    if (!f->refs) panic("file %p closed too often", (void *)f);
    int last = --f->refs == 0;
    if (last) vnode_put(f->v);
    UNLOCK();
    if (last) kfree(f);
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

long vfs_read(struct file *f, const struct iobuf *io, size_t n) {
    struct vnode *v = f->v;
    if (!(f->flags & C2O_O_READ)) return C2O_EBADF;
    if (v->type == C2O_T_DIR) return C2O_EISDIR;
    if (!v->ops->read) return C2O_EINVAL;
    if (n > C2O_IO_MAX) n = C2O_IO_MAX;
    if (v->ops->flags & VOPS_UNLOCKED_IO) return v->ops->read(v, 0, io, n);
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
    if (v->ops->flags & VOPS_UNLOCKED_IO) return v->ops->write(v, 0, io, n);
    LOCK();
    if (f->flags & C2O_O_APPEND) f->off = size_of(v);
    long r = v->ops->write(v, f->off, io, n);
    if (r > 0) f->off += (uint64_t)r;
    UNLOCK();
    return r;
}

long vfs_seek(struct file *f, int64_t off, int whence) {
    struct vnode *v = f->v;
    if (v->type == C2O_T_DEV) return C2O_EINVAL;   /* devices are streams */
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

int vfs_fstat(struct file *f, struct c2o_stat *st) {
    memset(st, 0, sizeof *st);
    LOCK();
    if (f->v->ops->stat) f->v->ops->stat(f->v, st);
    UNLOCK();
    return 0;
}

int vfs_readdir(struct file *f, struct c2o_dirent *ent) {
    if (f->v->type != C2O_T_DIR) return C2O_ENOTDIR;
    if (!(f->flags & C2O_O_READ)) return C2O_EBADF;
    memset(ent, 0, sizeof *ent);
    LOCK();
    int r = f->v->ops->readdir ? f->v->ops->readdir(f->v, f->off, ent) : 0;
    if (r == 1) f->off++;
    UNLOCK();
    return r;
}

/* ---- by path ---- */

int vfs_stat(const char *cwd, const char *path, size_t len, struct c2o_stat *st) {
    char abs[C2O_PATH_MAX];
    int r = path_resolve(cwd, path, len, abs);
    if (r < 0) return r;
    memset(st, 0, sizeof *st);
    struct vnode *v;
    LOCK();
    r = walk(abs, &v);
    if (!r) {
        if (v->ops->stat) v->ops->stat(v, st);
        vnode_put(v);
    }
    UNLOCK();
    return r;
}

int vfs_mkdir(const char *cwd, const char *path, size_t len) {
    char abs[C2O_PATH_MAX];
    int r = path_resolve(cwd, path, len, abs);
    if (r < 0) return r;
    struct vnode *v, *dir;
    const char *name;
    size_t nlen;
    LOCK();
    r = walk(abs, &v);
    if (!r) {
        vnode_put(v);
        r = C2O_EEXIST;
    } else if (r == C2O_ENOENT && !(r = walk_parent(abs, &dir, &name, &nlen))) {
        r = dir->ops->create ? dir->ops->create(dir, name, nlen, C2O_T_DIR, &v) : C2O_EROFS;
        if (!r) vnode_put(v);
        vnode_put(dir);
    }
    UNLOCK();
    return r;
}

int vfs_unlink(const char *cwd, const char *path, size_t len) {
    char abs[C2O_PATH_MAX];
    int r = path_resolve(cwd, path, len, abs);
    if (r < 0) return r;
    struct vnode *dir;
    const char *name;
    size_t nlen;
    LOCK();
    if (busy(abs)) {
        r = C2O_EBUSY;
    } else if (!(r = walk_parent(abs, &dir, &name, &nlen))) {
        r = dir->ops->remove ? dir->ops->remove(dir, name, nlen) : C2O_EROFS;
        vnode_put(dir);
    }
    UNLOCK();
    return r;
}

int vfs_resolve_dir(const char *cwd, const char *path, size_t len, char *out) {
    char abs[C2O_PATH_MAX];
    int r = path_resolve(cwd, path, len, abs);
    if (r < 0) return r;
    struct vnode *v;
    LOCK();
    r = walk(abs, &v);
    if (!r) {
        if (v->type != C2O_T_DIR) r = C2O_ENOTDIR;
        vnode_put(v);
    }
    UNLOCK();
    if (!r) memcpy(out, abs, strlen(abs) + 1);
    return r;
}

int vfs_read_file(const char *cwd, const char *path, size_t len, size_t max, void **buf, size_t *size) {
    char abs[C2O_PATH_MAX];
    int r = path_resolve(cwd, path, len, abs);
    if (r < 0) return r;
    struct vnode *v = 0;
    uint8_t *b = 0;
    uint64_t n = 0;
    LOCK();
    r = walk(abs, &v);
    if (!r) {
        if (v->type == C2O_T_DIR) r = C2O_EISDIR;
        else if (v->type != C2O_T_FILE || !v->ops->read) r = C2O_EINVAL;
        else if ((n = size_of(v)) > max) r = C2O_E2BIG;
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

int fd_install(struct fdtable *t, struct file *f) {
    for (int i = 0; i < C2O_FD_MAX; i++)
        if (!t->fd[i]) {
            t->fd[i] = f;
            return i;
        }
    return C2O_EMFILE;
}

struct file *fd_get(const struct fdtable *t, long fd) {
    return fd >= 0 && fd < C2O_FD_MAX ? t->fd[fd] : 0;
}

int fd_close(struct fdtable *t, long fd) {
    struct file *f = fd_get(t, fd);
    if (!f) return C2O_EBADF;
    t->fd[fd] = 0;
    vfs_close(f);
    return 0;
}

void fd_close_all(struct fdtable *t) {
    for (int i = 0; i < C2O_FD_MAX; i++) fd_close(t, i);
}

/* ---- the initial archive ---- */

int initfs_unpack(const void *archive, size_t len, const char *dir, uint64_t *bytes) {
    struct initfs_iter it;
    struct initfs_entry e;
    if (initfs_open(&it, archive, len)) return C2O_ENOEXEC;
    int n = 0, r;
    *bytes = 0;
    while ((r = initfs_next(&it, &e)) == 1) {
        char abs[C2O_PATH_MAX];
        int l = path_resolve(dir, e.name, e.name_len, abs);
        if (l < 0) return l;
        if (e.type == INITFS_DIR) {
            r = vfs_mkdir("/", abs, (size_t)l);
            if (r && r != C2O_EEXIST) return r;
        } else {
            struct file *f;
            r = vfs_open("/", abs, (size_t)l, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, &f);
            if (r) return r;
            for (uint64_t done = 0; done < e.size;) {
                struct iobuf io = IOBUF_KERNEL(e.data + done);
                long w = vfs_write(f, &io, e.size - done);
                if (w <= 0) {
                    vfs_close(f);
                    return w < 0 ? (int)w : C2O_ENOSPC;
                }
                done += (uint64_t)w;
            }
            vfs_close(f);
            *bytes += e.size;
        }
        n++;
    }
    return r < 0 ? C2O_ENOEXEC : n;
}
