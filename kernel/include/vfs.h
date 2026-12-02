/* The virtual file system (K6). File systems provide vnodes (one per file,
 * directory or device) with an operations table; the VFS keeps a mount
 * table, turns paths into vnodes, and gives out open files and per-process
 * file descriptor tables.
 *
 * Paths are canonicalised first (path.h), so the walk never sees "." or
 * "..": it starts at the root of the mount with the longest matching path
 * and looks up each remaining component.
 *
 * Locking: one sleeping lock (vfs_lock) covers the mount table, every
 * vnode's reference count, every file system's tree and data, and every
 * open file's offset. Device reads and writes (VOPS_UNLOCKED_IO) run
 * without it, since a console read can block for as long as nobody types. */
#ifndef C2O_VFS_H
#define C2O_VFS_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#include "pgtable.h"

/* Where data goes to or comes from: user memory in a process's tables
 * (pt set), or kernel memory (pt 0, addr a kernel pointer). */
struct iobuf {
    const struct pgtable *pt;
    uint64_t addr;
};
#define IOBUF_KERNEL(p) ((struct iobuf){ 0, (uint64_t)(uintptr_t)(p) })
/* Copy n bytes to io + at (out) or from it (in): 0, or C2O_EFAULT. */
int io_out(const struct iobuf *io, uint64_t at, const void *src, size_t n);
int io_in(const struct iobuf *io, uint64_t at, void *dst, size_t n);
int io_zero(const struct iobuf *io, uint64_t at, size_t n);
int io_check(const struct iobuf *io, size_t n, int write);

struct vnode;

#define VOPS_UNLOCKED_IO 1       /* read/write are called without vfs_lock */

struct vnode_ops {
    unsigned flags;
    /* Directories. lookup and create return the vnode with a reference
     * the caller owns. */
    int (*lookup)(struct vnode *dir, const char *name, size_t len, struct vnode **out);
    int (*create)(struct vnode *dir, const char *name, size_t len, int type, struct vnode **out);
    int (*remove)(struct vnode *dir, const char *name, size_t len);
    /* 1 and the entry at index, or 0 past the last. */
    int (*readdir)(struct vnode *dir, uint64_t index, struct c2o_dirent *out);
    /* Files and devices: bytes moved, or a negative error. */
    long (*read)(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n);
    long (*write)(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n);
    int (*truncate)(struct vnode *v, uint64_t size);
    void (*stat)(struct vnode *v, struct c2o_stat *st);
    /* The last reference is gone. */
    void (*release)(struct vnode *v);
};

struct vnode {
    const struct vnode_ops *ops;
    uint32_t refs;               /* under vfs_lock */
    int type;                    /* C2O_T_* */
};

/* References, vfs_lock held (file system code runs with it held). */
void vnode_get(struct vnode *v);
void vnode_put(struct vnode *v);

#define VFS_MOUNTS 8

/* Attach a file system's root at path ("/" first; later ones on an
 * existing directory). The mount table keeps the reference passed in. */
int vfs_mount(const char *path, struct vnode *root);

/* An open file. */
struct file {
    uint32_t refs;               /* under vfs_lock */
    unsigned flags;              /* C2O_O_READ/WRITE/APPEND */
    uint64_t off;
    struct vnode *v;
};

/* Paths are (path, len) pairs resolved against cwd (canonical). */
int vfs_open(const char *cwd, const char *path, size_t len, unsigned flags, struct file **out);
void vfs_close(struct file *f);                  /* drops one reference */
struct file *vfs_dup(struct file *f);            /* one more reference */
long vfs_read(struct file *f, const struct iobuf *io, size_t n);
long vfs_write(struct file *f, const struct iobuf *io, size_t n);
/* K8: read at off without moving the file's offset (regular files only). */
long vfs_pread(struct file *f, uint64_t off, const struct iobuf *io, size_t n);
long vfs_seek(struct file *f, int64_t off, int whence);
int vfs_fstat(struct file *f, struct c2o_stat *st);
int vfs_readdir(struct file *f, struct c2o_dirent *ent);
int vfs_stat(const char *cwd, const char *path, size_t len, struct c2o_stat *st);
int vfs_mkdir(const char *cwd, const char *path, size_t len);
int vfs_unlink(const char *cwd, const char *path, size_t len);
/* Resolve path to a directory and write its canonical form to
 * out[C2O_PATH_MAX] (for chdir). */
int vfs_resolve_dir(const char *cwd, const char *path, size_t len, char *out);
/* A whole regular file in one kmalloc'd buffer (for exec): 0 and *buf,
 * *size (kfree it), C2O_E2BIG over max bytes, or another error. */
int vfs_read_file(const char *cwd, const char *path, size_t len, size_t max, void **buf, size_t *size);

/* File descriptor tables: one per process, touched only by its own
 * thread (and its spawner before the process starts). */
struct fdtable { struct file *fd[C2O_FD_MAX]; };
int fd_install(struct fdtable *t, struct file *f);   /* the lowest free fd, or C2O_EMFILE */
struct file *fd_get(const struct fdtable *t, long fd);   /* 0 if not open */
int fd_close(struct fdtable *t, long fd);             /* 0 or C2O_EBADF */
void fd_close_all(struct fdtable *t);

/* RAM file system (ramfs.c): a new, empty one, its root with one
 * reference for the caller. 0 if out of memory. */
struct vnode *ramfs_new(void);
/* Pages of file data the ramfs instances hold (for reports and tests). */
uint64_t ramfs_data_pages(void);

/* Unpack an initfs archive (initfs.h) under dir (canonical). Returns the
 * number of entries, or a negative error (then some may be unpacked). */
int initfs_unpack(const void *archive, size_t len, const char *dir, uint64_t *bytes);

/* Kernel boot: ramfs at /, the embedded initfs, devfs at /dev. */
void vfs_init(void);
#endif
