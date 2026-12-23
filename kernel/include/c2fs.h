/* c2fs, C2O's own file system: the reader (disk lane D4, decision 027).
 * The format is docs/modules/c2fs-format.md; this code and tools/c2fs.py
 * are both written from it. Pure: blocks come through get/put callbacks
 * (the kernel's buffer cache, or memory in the host tests), and every
 * structure is checked before anything in it is followed (section 9 of
 * the format). Our own code. */
#ifndef C2O_C2FS_H
#define C2O_C2FS_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#ifdef __cplusplus
extern "C" {
#endif

#define C2FS_BS 4096
#define C2FS_ROOT 2
#define C2FS_NAME_MAX 255
#define C2FS_INLINE_MAX 152

#define C2FS_F_APPEND 0x100
#define C2FS_F_IMMUTABLE 0x200
#define C2FS_F_FOLD 0x1000
#define C2FS_F_INLINE 0x2000

/* C2O's attribute flags (C2O_ATTR_*) and an inode's: the first four bits
 * are the same, append-only is C2FS_F_APPEND. */
static inline uint32_t c2fs_attr(uint32_t disk) {
    return (disk & 0xfu) | (disk & C2FS_F_APPEND ? C2O_ATTR_APPEND : 0);
}
static inline uint32_t c2fs_attr_set(uint32_t disk, uint32_t attr) {
    return (disk & ~(uint32_t)(0xf | C2FS_F_APPEND)) | (attr & 0xfu) | (attr & C2O_ATTR_APPEND ? C2FS_F_APPEND : 0);
}

/* A block, held: 0 and *data (C2FS_BS bytes, read-only), *hold (give it
 * back to put) and *mark: a word kept with the block, zeroed whenever its
 * bytes are loaded from the disk or change, where the reader notes what it
 * has already checked (so a cached block is checksummed once, not on every
 * read); or an error. */
struct c2fs_io {
    void *ctx;
    int (*get)(void *ctx, uint64_t blk, const uint8_t **data, void **hold, uint32_t **mark);
    void (*put)(void *ctx, void *hold);
};

struct c2fs_sb {
    uint64_t compat, rocompat, incompat;
    uint64_t blocks, inodes;
    uint32_t bpg, ipg, groups, gdt_blocks;
    uint64_t jstart;
    uint32_t jlen, fold_version;
    uint64_t root, orphan;
    uint32_t state, mounts;
    uint64_t jseq, jtail, jhead;
    uint8_t uuid[16], hkey[16];
    char label[33];
    int64_t created, mounted, written;
    uint64_t free_blocks, free_inodes, group0;
    uint32_t itable;              /* inode table blocks per group */
};

struct c2fs {
    struct c2fs_io io;
    uint64_t nblocks;             /* the partition's blocks */
    struct c2fs_sb sb;
    int used_backup;              /* the primary superblock was bad */
    uint32_t seed;                /* crc32c of the UUID: where every checksum starts */
};

struct c2fs_inode {
    uint64_t ino;
    uint32_t gen;
    uint16_t type, mode;          /* C2O_T_FILE/DIR/LINK; 07777 */
    uint32_t uid, gid, flags, nlink;
    uint64_t size, blocks;
    int64_t atime, mtime, ctime, btime;
    uint64_t orphan;              /* the next on the orphan list (format section 7) */
    uint8_t area[152];
};

/* Check the superblock of a volume filling nblocks blocks, else (only if
 * the primary isn't a valid superblock at all) the backup in the last
 * block: 0; C2O_EIO (no valid superblock, or sizes that aren't the
 * layout's); C2O_ENOSYS (a valid superblock asking for incompat features
 * or a fold version we lack: refused, never passed over for an older
 * backup); C2O_EBUSY (the journal has records to replay: D5). */
int c2fs_open(struct c2fs *fs, struct c2fs_io io, uint64_t nblocks);
/* Inode ino, checked: 0 or C2O_EIO (C2O_ENOENT for a number out of range
 * or a free slot). */
int c2fs_iget(struct c2fs *fs, uint64_t ino, struct c2fs_inode *out);
/* The disk block holding file block lblk: 0 and *pblk (0 for a hole), or C2O_EIO. */
int c2fs_bmap(struct c2fs *fs, const struct c2fs_inode *n, uint64_t lblk, uint64_t *pblk);
/* Read up to len bytes at off (stopping at the size; holes read as zero)
 * into out: how many, or C2O_EIO. copy moves bytes out (memcpy-like) so the
 * kernel can copy straight to a program's memory: 0 or an error. */
typedef int (*c2fs_copy_fn)(void *cctx, uint64_t at, const void *src, size_t n);
long c2fs_read(struct c2fs *fs, const struct c2fs_inode *n, uint64_t off, size_t len, c2fs_copy_fn copy, void *cctx);
/* A directory's entry: 0 and *ino, *type; C2O_ENOENT; C2O_EIO;
 * C2O_EILSEQ (a folding directory and a name that isn't WTF-8). */
int c2fs_lookup(struct c2fs *fs, const struct c2fs_inode *dir, const char *name, size_t len, uint64_t *ino,
                uint16_t *type);
/* Walking a directory in key order. A zeroed cursor starts at the first
 * entry; each call gives the next (the first whose key is greater than the
 * last one given, so changes between calls are fine): 1 and the entry, 0
 * at the end, C2O_EIO. */
struct c2fs_cursor {
    uint64_t last_hash;           /* the last key given: the next entry is the first greater one */
    uint32_t last_seq, have_last;
    uint32_t done;
    uint64_t seen;                /* leaves stepped into (a bound on a bad chain) */
};
int c2fs_next(struct c2fs *fs, const struct c2fs_inode *dir, struct c2fs_cursor *c, char *name, uint16_t *nlen,
              uint64_t *ino, uint16_t *type);
/* A link's target: its length, at most cap bytes copied; or C2O_EIO. */
long c2fs_readlink(struct c2fs *fs, const struct c2fs_inode *n, char *buf, size_t cap);
/* Free blocks and inodes, summed from the group descriptors: 0 or C2O_EIO. */
int c2fs_counts(struct c2fs *fs, uint64_t *free_blocks, uint64_t *free_inodes);

/* The layout of a volume of L blocks (format section 1), for tests: 0 or -1. */
struct c2fs_layout {
    uint64_t jlen, G, group0, bpg, groups, ipg, itable;
};
int c2fs_layout(uint64_t L, struct c2fs_layout *out);
/* The name hash (format section 6), for tests: SHA-512(key ‖ name key). */
uint64_t c2fs_name_hash(const uint8_t key[16], const char *name_key, size_t n);
/* CRC-32C as the format defines it, over seed, number, bytes with the
 * 4-byte field at field_off counted as zero. */
uint32_t c2fs_crc(uint32_t seed, uint64_t number, const uint8_t *data, size_t n, size_t field_off);

#ifdef C2O_KERNEL
struct blkdev;
/* Mount the c2fs volume on d at path (made if missing; c2fs_vfs.c):
 * read-write (D5: the journal replayed, the orphan list finished, a commit
 * thread) unless C2FS_MOUNT_RO or the device is read-only. 0 or an error:
 * C2O_EIO (not a valid volume), C2O_EBUSY (read-only, and a journal to
 * replay), C2O_ENOSYS (features we lack). A read-write volume whose
 * recovery failed a check is mounted read-only (the console says so). */
#define C2FS_MOUNT_RO 1
int c2fs_mount(struct blkdev *d, const char *path, unsigned flags);
int c2fs_mount_ro(struct blkdev *d, const char *path);
/* Power-off: every read-write volume checkpointed and marked clean. */
void c2fs_power_off(void);
/* Tests: check the (first) read-write volume with c2fs_fsck: problems, or -1 if none is mounted. */
int c2fs_check(const char *path, char *msgs, size_t cap);
#endif

#ifdef __cplusplus
}
#endif
#endif
