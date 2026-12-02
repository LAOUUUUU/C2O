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
#include "kmutex.h"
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
struct file;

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
    /* G5, optional (devices; decision 025). open is asked before an open
     * file on v is handed out: 0, or an error that fails the open
     * (C2O_EBUSY: an exclusive device in use). close is told once that
     * file's last reference is gone. devctl runs a device-control call
     * (vfs_devctl): arg is len bytes at io. All three run without
     * vfs_lock and may sleep. */
    int (*open)(struct vnode *v, unsigned flags);
    void (*close)(struct vnode *v);
    long (*devctl)(struct vnode *v, uint32_t op, const struct iobuf *io, uint64_t len);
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
/* G5: a device-control call on f's device: its result, or C2O_EINVAL if
 * f isn't a device with devctl. */
long vfs_devctl(struct file *f, uint32_t op, const struct iobuf *io, uint64_t len);
int vfs_stat(const char *cwd, const char *path, size_t len, struct c2o_stat *st);
int vfs_mkdir(const char *cwd, const char *path, size_t len);
int vfs_unlink(const char *cwd, const char *path, size_t len);
/* Resolve path to a directory and write its canonical form to
 * out[C2O_PATH_MAX] (for chdir). */
int vfs_resolve_dir(const char *cwd, const char *path, size_t len, char *out);
/* A whole regular file in one kmalloc'd buffer (for exec): 0 and *buf,
 * *size (kfree it), C2O_E2BIG over max bytes, or another error. */
int vfs_read_file(const char *cwd, const char *path, size_t len, size_t max, void **buf, size_t *size);

/* File descriptor tables: one per process. K9: every thread of the
 * process uses it, so it has a lock (order: the table's, then vfs_lock),
 * and fd_get hands out a reference of the caller's own: another thread
 * may close the fd while the file is in use. A zeroed table is empty and
 * ready. */
struct fdtable {
    struct kmutex lock;
    struct file *fd[C2O_FD_MAX];
};
int fd_install(struct fdtable *t, struct file *f);   /* the lowest free fd (takes f's reference), or C2O_EMFILE */
/* Two at once (a pipe's ends): 0 and fds[0], fds[1], or C2O_EMFILE and
 * neither installed (the references stay the caller's). */
int fd_install2(struct fdtable *t, struct file *a, struct file *b, int fds[2]);
struct file *fd_get(struct fdtable *t, long fd);      /* a new reference (vfs_close it), or 0 if not open */
int fd_close(struct fdtable *t, long fd);             /* 0 or C2O_EBADF */
/* Close fd only if it still holds f (another thread may have reused the
 * number): 0 or C2O_EBADF. */
int fd_close_file(struct fdtable *t, long fd, const struct file *f);
void fd_close_all(struct fdtable *t);
/* newfd becomes a copy of fd (closed first if open; nothing if the same);
 * newfd -1: the lowest free one. The fd, C2O_EBADF or C2O_EMFILE. */
int fd_dup2(struct fdtable *t, long fd, long newfd);
/* An empty table dst gets dst->fd[i] = src's map[i] (-1: closed) for i < n:
 * 0, C2O_EINVAL (n over C2O_FD_MAX, an entry under -1) or C2O_EBADF (an
 * fd not open in src); on an error dst stays empty. */
int fd_copy(struct fdtable *dst, struct fdtable *src, const int32_t *map, long n);

/* RAM file system (ramfs.c): a new, empty one, its root with one
 * reference for the caller. 0 if out of memory. */
struct vnode *ramfs_new(void);
/* Pages of file data the ramfs instances hold (for reports and tests). */
uint64_t ramfs_data_pages(void);

/* Unpack an initfs archive (initfs.h) under dir (canonical). Returns the
 * number of entries, or a negative error (then some may be unpacked). */
int initfs_unpack(const void *archive, size_t len, const char *dir, uint64_t *bytes);

/* K9: 1 if the calling thread holds the VFS lock (lock-order checks). */
int vfs_lock_held(void);

/* K9: a new open file on v (taking the caller's reference to v), for
 * objects that aren't in a directory (pipes): 0 or C2O_ENOMEM. */
int vfs_file_new(struct vnode *v, unsigned flags, struct file **out);

/* Kernel boot: ramfs at /, the embedded initfs, devfs at /dev. */
void vfs_init(void);
/* G5: a driver adds a device node: /dev/name, or /dev/dir/name (dir made
 * on first use; one level). Boot only, before init runs. v stays the
 * driver's (static, refs starting at 1). 0, C2O_EINVAL (a name empty,
 * longer than 15 bytes or with a '/'), C2O_EEXIST, C2O_ENOSPC (full). */
int devfs_add(const char *dir, const char *name, struct vnode *v);
/* The inode number devfs gives an added node (for the driver's stat), 0
 * if it isn't one. */
uint64_t devfs_ino(const struct vnode *v);
#endif
