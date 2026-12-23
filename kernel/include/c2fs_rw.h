/* c2fs read-write (disk lane D5, decision 027): the writer, its journal,
 * the orphan list and the checker, over the buffer cache. The format is
 * docs/modules/c2fs-format.md (sections 7 and 8 for what D5 adds).
 *
 * Pure: blocks come from a struct bcache (the kernel's, or one over the
 * crash disk in the host tests), memory and the clock from c2w_env. Not
 * thread-safe: the caller runs one call at a time per volume (the kernel
 * glue holds the volume's lock around each). Every change is made in a
 * transaction; c2w_commit makes the running one durable (the commit
 * thread calls it every few seconds), c2w_sync and c2w_fsync commit and
 * flush, c2w_unmount checkpoints and marks the volume clean.
 * Our own code. */
#ifndef C2O_C2FS_RW_H
#define C2O_C2FS_RW_H
#include "bcache.h"
#include "c2fs.h"

#ifdef __cplusplus
extern "C" {
#endif

struct c2w_env {
    void *ctx;
    void *(*alloc)(void *ctx, size_t n);          /* zeroed memory, or 0 */
    void (*free)(void *ctx, void *p);
    int64_t (*now)(void *ctx);                    /* ns since 1970 UTC */
    /* Tests: called as each commit starts, before anything is written
     * (seq is the transaction's sequence number). May be 0. */
    void (*on_commit)(void *ctx, uint64_t seq);
};

/* An inode in memory: one per inode while anyone uses it (c2w_iget ..
 * c2w_iput). in is the truth (written through to the cache on every
 * change). */
struct c2ext;
struct c2ino {
    struct c2fs_inode in;
    uint32_t refs;
    uint32_t on_orphan;           /* on the orphan list */
    struct c2ino *hnext;
    /* The extent map, loaded on first need (files and long links). */
    struct c2ext *ext;
    uint32_t next, ext_cap, ext_loaded;
    uint64_t *tree;               /* the tree blocks it uses now */
    uint32_t ntree, tree_cap;
    void *user;                   /* the kernel glue's vnode */
};

struct c2w;

/* Mount flags. */
#define C2W_NO_ORPHANS 1          /* tests: leave the orphan list alone */

/* Mount the volume read-write: replay the journal if it holds
 * transactions, finish the orphan list, mark the volume in use (RECOVER).
 * 0 and *out; C2O_EIO (not a valid volume, or the journal or the orphan
 * list failed a check), C2O_ENOSYS (features we lack), C2O_ENOMEM,
 * C2O_EINVAL (a cache too small to hold a transaction). */
int c2w_mount(struct c2w **out, struct bcache *c, uint64_t nblocks, struct c2w_env env, unsigned flags);
/* Checkpoint, mark clean, free everything. No inode may be held. 0 or an error (the volume is freed anyway). */
int c2w_unmount(struct c2w *w);
/* Power-off: checkpoint and mark the volume clean while inodes may still
 * be held (files open, maybe removed: the orphan list keeps them for the
 * next mount); from then on the volume is read-only. 0 or an error. */
int c2w_shutdown(struct c2w *w);
/* Tests: the power is gone: free everything, write nothing. */
void c2w_abandon(struct c2w *w);
/* The reader's view (for c2fs_read, c2fs_lookup, c2fs_next, c2fs_readlink on ip->in). */
struct c2fs *c2w_fs(struct c2w *w);

/* Inodes. iget: 0 and *out (held), C2O_ENOENT, C2O_EIO. iput gives it
 * back; the last put of an inode with no names frees it. */
int c2w_iget(struct c2w *w, uint64_t ino, struct c2ino **out);
void c2w_iput(struct c2w *w, struct c2ino *ip);
void c2w_ihold(struct c2ino *ip);
/* A copy of inode ino as it is now (the held one's if someone holds it),
 * taking no reference and changing nothing: for listings. c2fs_iget's
 * errors. */
int c2w_peek(struct c2w *w, uint64_t ino, struct c2fs_inode *out);

/* What a new inode gets. */
struct c2w_new {
    uint16_t type, mode;          /* C2O_T_FILE/DIR/LINK; 07777 */
    uint32_t uid, gid;
    const char *target;           /* a link's */
    size_t target_len;
};

/* The changes. Names are 1..255 bytes, no '/' or NUL (the VFS checks);
 * in a folding directory they must be WTF-8 (C2O_EILSEQ). Errors besides
 * those listed: C2O_ENOSPC (no blocks or inodes), C2O_EIO (a check
 * failed, or the device did: the volume turns read-only), C2O_EROFS (it
 * is read-only). */
int c2w_create(struct c2w *w, struct c2ino *dir, const char *name, size_t len, const struct c2w_new *nw,
               struct c2ino **out);                      /* C2O_EEXIST, C2O_ENOENT (dir removed) */
int c2w_link(struct c2w *w, struct c2ino *dir, const char *name, size_t len, struct c2ino *ip);
                                                         /* C2O_EEXIST, C2O_EISDIR, C2O_ENOENT (ip has no names) */
int c2w_remove(struct c2w *w, struct c2ino *dir, const char *name, size_t len);   /* C2O_ENOENT, C2O_ENOTEMPTY */
int c2w_rename(struct c2w *w, struct c2ino *odir, const char *oname, size_t olen, struct c2ino *ndir,
               const char *nname, size_t nlen, unsigned flags);
               /* C2O_ENOENT, C2O_EEXIST (NOREPLACE), C2O_EINVAL (a directory under itself), C2O_ENOTDIR,
                * C2O_EISDIR, C2O_ENOTEMPTY */
typedef int (*c2w_copyin_fn)(void *cctx, uint64_t at, void *dst, size_t n);
/* Write n bytes at off (from copy): how many, or an error if none. */
long c2w_write(struct c2w *w, struct c2ino *ip, uint64_t off, size_t n, c2w_copyin_fn copy, void *cctx);
int c2w_truncate(struct c2w *w, struct c2ino *ip, uint64_t size);
/* Set what mask says (C2O_SET_* bits of struct c2o_setattr, passed apart so this stays pure). */
struct c2w_attr {
    uint32_t mask, mode, uid, gid, flags;
    int64_t atime, mtime, btime;
};
int c2w_setattr(struct c2w *w, struct c2ino *ip, const struct c2w_attr *a);

/* Make everything so far durable (commit, flush). fsync is the same
 * (one journal: committing the file commits everything). */
int c2w_sync(struct c2w *w);
/* Commit the running transaction if there is one (the commit thread). */
int c2w_commit(struct c2w *w);
/* Checkpoint: commit, write everything home, empty the journal. */
int c2w_checkpoint(struct c2w *w);
/* Free blocks and inodes (allocatable now or after the next checkpoint). */
void c2w_counts(struct c2w *w, uint64_t *free_blocks, uint64_t *free_inodes);
int c2w_readonly(struct c2w *w);
/* Read-only because something failed (not a clean c2w_shutdown): changes may be lost. */
int c2w_failed(struct c2w *w);
/* What fsync answers: c2w_sync, 0 once shut down cleanly, C2O_EIO after a failure. */
int c2w_fsync(struct c2w *w);

/* Statistics, for tests. */
struct c2w_stats {
    uint64_t commits, checkpoints, replayed, orphans_done, running;   /* running: blocks in the open transaction */
};
void c2w_stats(struct c2w *w, struct c2w_stats *s);

/* The checker (c2fs_fsck.c): every rule of the format over a volume with
 * an empty journal, through io. Problems found (0: clean); up to max of
 * them described into msgs (each a line, NUL-terminated, cap bytes). */
int c2fs_fsck(struct c2fs *fs, void *(*alloc)(size_t), void (*free_fn)(void *), char *msgs, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
