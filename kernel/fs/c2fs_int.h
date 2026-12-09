/* c2fs inside: what the reader (c2fs_read.c) and the writer (c2fs_rw.c,
 * c2fs_journal.c, c2fs_fsck.c) share. The on-disk constants, little-endian
 * access, and the reader's checked access to nodes, so the writer never
 * follows a block it hasn't checked either. Not for anything outside
 * kernel/fs/c2fs_*. Our own code. */
#ifndef C2O_C2FS_INT_H
#define C2O_C2FS_INT_H
#include "c2fs.h"

#define SB_MAGIC 0x53463243u
#define IN_MAGIC 0x4E493243u
#define EXTN_MAGIC 0x4E545845u
#define DIRN_MAGIC 0x4E524944u
#define JD_MAGIC 0x444A3243u
#define JC_MAGIC 0x434A3243u
#define EX_MAGIC 0x5845u
#define INCOMPAT_JOURNAL 1ull
#define INCOMPAT_RECOVER 2ull
#define EXT_LEAF_MAX 169
#define EXT_INDEX_MAX 254
#define ROOT_EXT_MAX 6
#define ROOT_INDEX_MAX 9
#define DIR_INTERNAL_MAX 169
#define MAX_DEPTH 6
#define JD_TAGS 508

static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static inline void st16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static inline void st32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static inline void st64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static inline void mcopy(void *d, const void *s, size_t n) {
    uint8_t *a = d;
    const uint8_t *b = s;
    for (size_t i = 0; i < n; i++) a[i] = b[i];
}
static inline void mzero(void *d, size_t n) {
    uint8_t *a = d;
    for (size_t i = 0; i < n; i++) a[i] = 0;
}

/* A block held through fs->io: data (read-only here), the hold, the mark. */
struct held {
    const uint8_t *d;
    void *hold;
    uint32_t *mark;
};

struct key {
    uint64_t hash;
    uint32_t seq;
};
static inline int key_lt(struct key a, struct key b) { return a.hash < b.hash || (a.hash == b.hash && a.seq < b.seq); }

/* What a block's mark says has been checked (zeroed by the cache whenever the bytes change). */
#define MARK_NODE 1u      /* a tree node: magic, checksum and own number */
#define MARK_LEAF 2u      /* a directory leaf's records and key order */

int c2fs_i_get(struct c2fs *fs, uint64_t blk, struct held *h);
void c2fs_i_put(struct c2fs *fs, struct held *h);
uint64_t c2fs_i_group_start(const struct c2fs *fs, uint64_t g);
uint64_t c2fs_i_group_blocks(const struct c2fs *fs, uint64_t g);
/* blk is in some group's data area / blk .. blk+len-1 are, in one group. */
int c2fs_i_data_block(const struct c2fs *fs, uint64_t blk);
int c2fs_i_data_run(const struct c2fs *fs, uint64_t blk, uint64_t len);
/* A checked tree node (magic, checksum, own number, owner, depth, count): 0 and h held, or C2O_EIO. */
int c2fs_i_node_get(struct c2fs *fs, uint64_t blk, uint32_t magic, uint64_t owner, unsigned depth, struct held *h);
/* A checked directory leaf (records inside it, keys increasing). */
int c2fs_i_leaf_get(struct c2fs *fs, uint64_t blk, uint64_t owner, struct held *h);
int c2fs_i_leaf_ok(const uint8_t *d);
/* A directory's tree root and depth (C2O_ENOTDIR, C2O_EIO). */
int c2fs_i_dir_root(const struct c2fs_inode *d, uint64_t *root, unsigned *depth);
/* The key a name has in dir (folded in a FOLD directory): 0, C2O_EILSEQ or C2O_ENOENT (too long). */
int c2fs_i_name_key(struct c2fs *fs, const struct c2fs_inode *dir, const char *name, size_t len, uint64_t *hash);
/* The checked group descriptor g's free counts and directories. */
int c2fs_i_gd(struct c2fs *fs, uint64_t g, uint32_t *free_blocks, uint32_t *free_inodes, uint32_t *dirs);
/* Check a superblock image at block at as the format says: 0, 1 (not a
 * valid superblock), C2O_ENOSYS. Fills fs->sb and fs->seed when valid. */
int c2fs_i_check_sb(struct c2fs *fs, const uint8_t *d, uint64_t at);

/* ---- the writer (c2fs_write.c, c2fs_journal.c) ---- */
#ifdef C2FS_WRITER
#include "c2fs_rw.h"

struct c2ext {
    uint64_t lblk, pblk;
    uint32_t len;
};

#define IHASH 256

struct c2w {
    struct c2fs fs;
    struct bcache *c;
    struct c2w_env env;
    unsigned flags;
    int ro;                       /* a failure made it read-only */
    uint8_t sbimg[512];           /* the superblock as last read: fields we don't change stay as they were */
    /* groups, from the descriptors (the truth on disk) */
    uint32_t *gfree_b, *gfree_i, *gdirs;
    uint64_t free_b, free_i;
    /* blocks freed since the last checkpoint: not reused until it (format section 8, rule 4) */
    uint8_t **busy;               /* per group, a bitmap or 0 */
    uint64_t nbusy;
    /* the running transaction */
    struct bbuf **tx;             /* its blocks, pinned */
    uint64_t *txh;                /* hash of their numbers (0 = empty slot) */
    uint32_t ntx, txh_size, max_tx;
    uint64_t seq, head;           /* the journal: the next sequence number, where it goes */
    uint32_t max_log;             /* log blocks of the largest transaction */
    /* inodes in memory */
    struct c2ino *ihash[IHASH];
    uint32_t gen;
    struct c2w_stats st;
    uint8_t scratch[2][C2FS_BS];
    /* D5 review: what a directory change needs, made at mount, so nothing
     * in a handle waits on the allocator */
    uint8_t limg[C2FS_BS];        /* a leaf's copy (dadd, ddel) */
    uint8_t ient[24 * (DIR_INTERNAL_MAX + 1)];   /* an internal node's entries (iinsert) */
    void *lrecs;                  /* LREC_MAX struct lrec (c2fs_write.c) */
    uint64_t changes;             /* c2j_add calls: an operation that fails after one fails the volume */
    int shut;                     /* c2w_shutdown: read-only, but nothing lost */
    int jio;                      /* replay: a journal block couldn't be read */
};

/* journal (c2fs_journal.c) */
int c2j_add(struct c2w *w, struct bbuf *b);              /* b held, changed: dirty, pin, in the transaction */
int c2j_begin(struct c2w *w, uint32_t credits);          /* room for a handle of that many blocks */
int c2j_commit(struct c2w *w);
int c2j_checkpoint(struct c2w *w);
int c2j_replay(struct c2w *w);
int c2j_sb_write(struct c2w *w, int both, int flush);    /* the superblock, from w->fs.sb, home (no journal) */
int c2j_sb_dirty(struct c2w *w);                         /* the superblock into the transaction */
void c2j_fail(struct c2w *w);                            /* turn read-only */
void c2j_busy_clear(struct c2w *w);
uint32_t c2j_crc(struct c2w *w, uint64_t number, const uint8_t *d, size_t n, size_t field);
#endif

#endif
