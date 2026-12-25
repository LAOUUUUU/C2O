/* The virtual file system (K6). File systems provide vnodes (one per file,
 * directory or device) with an operations table; the VFS keeps a mount
 * table, turns paths into vnodes, and gives out open files and per-process
 * file descriptor tables.
 *
 * Paths are canonicalised first (path.h), so the walk never sees "." or
 * "..". K10: the walk goes component by component from "/", entering a
 * mount wherever the path walked so far is a mount point, replacing a
 * symbolic link by its target (spliced in lexically, at most
 * C2O_SYMLOOP_MAX times), and for processes whose personality has an
 * overlay, looking names up in the overlay first (a read-only union, see
 * vfs_overlay_add). Decision 024.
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
struct waitq;

#define VOPS_UNLOCKED_IO 1       /* read/write are called without vfs_lock */
/* Disk lane D1 (decision 027): with VOPS_UNLOCKED_IO, read and write get
 * the open file's offset (the range reserved under vfs_lock, so sharers
 * never touch the same bytes; the call made without it; the offset wound
 * back after a short call unless someone moved it meanwhile), and seek
 * works (SEEK_END from the size stat gives). Block devices; c2fs's data
 * path later. */
#define VOPS_POSITIONED 2
/* N1, with VOPS_UNLOCKED_IO: one read or write is one message, given to
 * read and write whole and with the program's own memory in the iobuf
 * (vm_vfs_io doesn't cut it up or copy it). Sockets. */
#define VOPS_WHOLE_IO 4

/* What a new node starts with (K10). */
struct vnode_new {
    int type;                    /* C2O_T_FILE, C2O_T_DIR or C2O_T_LINK */
    uint32_t mode, uid, gid;
    const char *target;          /* C2O_T_LINK: the link's target, target_len bytes */
    size_t target_len;
};

struct vnode_ops {
    unsigned flags;
    /* Directories. lookup and create return the vnode with a reference
     * the caller owns. A file system that folds names (C2O_FS_FOLD) does
     * the folding itself in lookup, create, remove and rename. */
    int (*lookup)(struct vnode *dir, const char *name, size_t len, struct vnode **out);
    int (*create)(struct vnode *dir, const char *name, size_t len, const struct vnode_new *n, struct vnode **out);
    int (*remove)(struct vnode *dir, const char *name, size_t len);
    /* K10: move old (in odir) to new (in ndir), both directories of this
     * file system; flags C2O_RENAME_*. POSIX's replace rules; a directory
     * may not move under itself (C2O_EINVAL). */
    int (*rename)(struct vnode *odir, const char *oname, size_t olen, struct vnode *ndir, const char *nname,
                  size_t nlen, unsigned flags);
    /* 1 and the entry at index, or 0 past the last. */
    int (*readdir)(struct vnode *dir, uint64_t index, struct c2o_dirent *out);
    /* Files and devices: bytes moved, or a negative error. */
    long (*read)(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n);
    long (*write)(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n);
    int (*truncate)(struct vnode *v, uint64_t size);
    void (*stat)(struct vnode *v, struct c2o_stat *st);
    /* K10, all optional: everything about it (the VFS fills dev; without
     * statx the VFS builds one from stat), changes to it, a link's target
     * (its length; at most cap bytes copied), the file system's figures. */
    void (*statx)(struct vnode *v, struct c2o_statx *st);
    int (*setattr)(struct vnode *v, const struct c2o_setattr *a);
    long (*readlink)(struct vnode *v, char *buf, size_t cap);
    void (*statfs)(struct vnode *v, struct c2o_statfs *st);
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
    /* K11b, optional: what holds now (C2O_WAIT_READ/WRITE/HUP), and in *q
     * the queue that moves whenever that may have changed (the same one
     * every time). Runs without vfs_lock and doesn't block for long. */
    unsigned (*ready)(struct vnode *v, struct waitq **q);
    /* N1, optional, under vfs_lock: a reference to an open file on v went,
     * and refs are left (at least 1). Calls blocked on the file hold one
     * each: when only theirs are left, no fd leads to it any more (sockets
     * then end them). Must not sleep. */
    void (*dropped)(struct vnode *v, uint32_t refs);
    /* Disk lane D7, optional: the file's size, or an error if the file
     * system can't tell right now (appends use it; without it, stat's). */
    int (*size)(struct vnode *v, uint64_t *out);
    /* Disk lane D5, optional. link: another name (in dir, a directory of
     * this file system) for target, not a directory (C2O_EISDIR). fsync:
     * v's changes durable (flags C2O_FSYNC_*); a file system without it
     * keeps nothing to flush. Both run without vfs_lock for fsync (it
     * waits for the disk); link runs under it like create. */
    int (*link)(struct vnode *dir, const char *name, size_t len, struct vnode *target);
    /* Disk lane D6, optional, mount roots only, under vfs_lock: close the
     * file system root and all, or C2O_EBUSY (anything in it still in
     * use) with nothing done. An error after that means it is gone but
     * didn't close cleanly. */
    int (*unmount)(struct vnode *root);
    int (*fsync)(struct vnode *v, unsigned flags);
};

struct vnode {
    const struct vnode_ops *ops;
    uint32_t refs;               /* under vfs_lock */
    int type;                    /* C2O_T_* */
    uint64_t priv;               /* U1, a device: only a holder of this C2O_PRIV_* opens it (0: its mode decides) */
};

/* References, vfs_lock held (file system code runs with it held). */
void vnode_get(struct vnode *v);
void vnode_put(struct vnode *v);

#define VFS_MOUNTS 16

/* Attach a file system's root at path ("/" first; later ones on an
 * existing directory). The mount table keeps the reference passed in. */
int vfs_mount(const char *path, struct vnode *root);
/* D6: the same, recording what it came from (src, under 24 bytes, for
 * /dev/mounts; 0 for none). */
int vfs_mount_src(const char *path, struct vnode *root, const char *src);
/* D6: take the mount at path away (flags 0): C2O_EINVAL if it isn't a
 * mount point or its file system can't be unmounted, C2O_EBUSY for "/",
 * a mount below it, or files in it in use; else 0 (or the error closing
 * it met: it is gone either way). */
int vfs_umount(const char *cwd, const char *path, size_t len, unsigned flags);
/* D6: /dev/mounts ("PATH KIND SOURCE rw|ro" per line; a space, tab,
 * newline or backslash in PATH or SOURCE as \ooo). */
extern struct vnode vfs_mounts_node;

/* An open file. */
struct file {
    uint32_t refs;               /* under vfs_lock */
    unsigned flags;              /* C2O_O_READ/WRITE/APPEND, FILE_* */
    uint64_t off;
    struct vnode *v;
    struct vnode *under;         /* K10: a merged directory's real half (readdir), or 0 */
    uint32_t dev;                /* K10: the mount it came from (statx) */
};
#define FILE_OVERLAY 0x100       /* K10: it came from an overlay: read-only, metadata too */

/* Paths are (path, len) pairs resolved against cwd (canonical). */
int vfs_open(const char *cwd, const char *path, size_t len, unsigned flags, struct file **out);
/* K10: with the new file's mode (0: 0644) and C2O_O_NOFOLLOW. */
int vfs_open_mode(const char *cwd, const char *path, size_t len, unsigned flags, uint32_t mode, struct file **out);
void vfs_close(struct file *f);                  /* drops one reference */
struct file *vfs_dup(struct file *f);            /* one more reference */
uint32_t vfs_file_refs(const struct file *f);    /* N1: how many there are now */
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
int vfs_mkdir(const char *cwd, const char *path, size_t len);   /* mode 0755 */
int vfs_mkdir_mode(const char *cwd, const char *path, size_t len, uint32_t mode);   /* C2O_MODE_SET as for open */
int vfs_unlink(const char *cwd, const char *path, size_t len);
/* K10. flags: C2O_AT_NOFOLLOW (statx, setattr); C2O_RENAME_* (rename). */
int vfs_statx(const char *cwd, const char *path, size_t len, unsigned flags, struct c2o_statx *st);
int vfs_fstatx(struct file *f, struct c2o_statx *st);
int vfs_setattr(const char *cwd, const char *path, size_t len, unsigned flags, const struct c2o_setattr *a);
int vfs_fsetattr(struct file *f, const struct c2o_setattr *a);
int vfs_rename(const char *cwd, const char *old, size_t olen, const char *new_, size_t nlen, unsigned flags);
int vfs_symlink(const char *cwd, const char *target, size_t tlen, const char *path, size_t len);
/* D5: path becomes another name of old (old's last component not followed). */
int vfs_link(const char *cwd, const char *old, size_t olen, const char *path, size_t len);
/* D5: f's file durable (vfs_lock not held while waiting). */
int vfs_fsync(struct file *f, unsigned flags);
/* D5: every mounted file system's changes durable: 0 or the first error. */
int vfs_sync(void);
/* The target's length; at most cap bytes of it copied to buf (no NUL). */
long vfs_readlink(const char *cwd, const char *path, size_t len, char *buf, size_t cap);
int vfs_statfs(const char *cwd, const char *path, size_t len, struct c2o_statfs *st);
int vfs_ftruncate(struct file *f, uint64_t size);
/* Resolve path to a directory and write its canonical form to
 * out[C2O_PATH_MAX] (for chdir). */
int vfs_resolve_dir(const char *cwd, const char *path, size_t len, char *out);
/* D6: the vnode at path (links followed), with a reference; give it back
 * with vfs_vnode_put. */
int vfs_vnode(const char *cwd, const char *path, size_t len, struct vnode **out);
void vfs_vnode_put(struct vnode *v);
/* A whole regular file in one kmalloc'd buffer (for exec): 0 and *buf,
 * *size (kfree it), C2O_E2BIG over max bytes, or another error. */
int vfs_read_file(const char *cwd, const char *path, size_t len, size_t max, void **buf, size_t *size);

/* File descriptor tables: one per process. K9: every thread of the
 * process uses it, so it has a lock (order: the table's, then vfs_lock),
 * and fd_get hands out a reference of the caller's own: another thread
 * may close the fd while the file is in use. A zeroed table is empty and
 * ready. */
#define FD_INLINE 32             /* K10: fds 0-31 live in the table, 32 up in a block made when needed */
struct fdtable {
    struct kmutex lock;
    struct file *fd[FD_INLINE];
    struct file **more;          /* K10: fds FD_INLINE .. C2O_FD_MAX-1, or 0 (freed by fd_close_all) */
};
int fd_install(struct fdtable *t, struct file *f);   /* the lowest free fd (takes f's reference), or C2O_EMFILE */
/* Two at once (a pipe's ends): 0 and fds[0], fds[1], or C2O_EMFILE and
 * neither installed (the references stay the caller's). */
int fd_install2(struct fdtable *t, struct file *a, struct file *b, int fds[2]);
/* K11b: n files at the lowest free fds, each with a reference of its own
 * (the caller keeps its): 0 and fds[], or C2O_EMFILE and none installed. */
int fd_install_n(struct fdtable *t, struct file *const *f, int n, int *fds);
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
 * reference for the caller. 0 if out of memory. K10: ramfs_new_flags
 * with RAMFS_FOLD makes a case-insensitive, case-preserving one. */
struct vnode *ramfs_new(void);
#define RAMFS_FOLD 1
struct vnode *ramfs_new_flags(unsigned flags);
#define RAMFS_FILE_MAX (1ull << 39)   /* bytes per file (512 GiB, sparse) */
/* K10: a new RAM file system mounted at path: 0 or an error (nothing kept). */
int vfs_mount_ram(const char *path, unsigned flags);
/* An instance that was never mounted and holds nothing: freed. */
void ramfs_free_empty(struct vnode *root);
/* Pages of file data the ramfs instances hold (for reports and tests). */
uint64_t ramfs_data_pages(void);

/* Unpack an initfs archive (initfs.h) under dir (canonical). Returns the
 * number of entries, or a negative error (then some may be unpacked).
 * passed, if not 0, is told after each entry how far the archive is done
 * with: nothing before that is read again, so its memory may go. */
int initfs_unpack(const void *archive, size_t len, const char *dir, uint64_t *bytes, void (*passed)(const void *upto));

/* K9: 1 if the calling thread holds the VFS lock (lock-order checks). */
int vfs_lock_held(void);

/* K9: a new open file on v (taking the caller's reference to v), for
 * objects that aren't in a directory (pipes): 0 or C2O_ENOMEM. */
int vfs_file_new(struct vnode *v, unsigned flags, struct file **out);

/* K10: path overlays (decision 024). A personality (key: its struct
 * personality, or any pointer that names one view) gets "prefix" (a
 * canonical path other than "/", 8 per key, 16 in all) backed by the
 * directory "target" (canonical, not under an overlay itself). For its
 * processes, names under prefix are looked up in target first (target's
 * entry wins; two directories merge, target's entries listed first);
 * changing anything that comes from target is C2O_EROFS; new names go to
 * the real tree. 0, C2O_EINVAL, C2O_EEXIST (prefix taken for that key) or
 * C2O_ENOMEM (full). vfs_overlay_drop removes a key's entries. */
int vfs_overlay_add(const void *key, const char *prefix, const char *target);
void vfs_overlay_drop(const void *key);
/* The same, recording the module that added it (the service table passes
 * the module whose init runs); the module loader drops a module's entries
 * when it goes (init failed, or unloaded). */
int vfs_overlay_add_owned(const void *key, const void *owner, const char *prefix, const char *target);
void vfs_overlay_drop_owner(const void *owner);
/* The calling thread's view: its process's personality, or 0 (kernel
 * threads, and processes of personalities without overlays). Provided by
 * the kernel (process.c) or a test. */
const void *vfs_view(void);
/* U1: and its process's credential (cred.h), which stays its while the call
 * runs; 0 in a kernel thread: no checks. Every call by path needs search
 * permission on each directory walked, and then what cred.h says; what a
 * file was opened for holds as long as it is open. */
struct cred;
const struct cred *vfs_cred(void);
/* May the caller run the open file f: 0 or C2O_EACCES. */
int vfs_may_run(struct file *f);
/* The mode for a file from an archive that has none: 0755 for a program
 * (ELF or Mach-O by its first bytes), 0644 for anything else. */
uint32_t vfs_archive_mode(const void *data, size_t len);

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
