/* c2fs, the reader (disk lane D4, decision 027). Written from
 * docs/modules/c2fs-format.md alone; tools/c2fs.py is the other side.
 * Nothing on the disk is followed before it is checked (format section
 * 9): magic, checksum (CRC-32C over the UUID, the object's number, its
 * bytes), its own number, its owner, its depth, counts within limits,
 * keys in order, pointers into a group's data area. Pure: blocks come
 * through fs->io. Host-tested by tests/host/test_c2fs.c. Our own code. */
#include "c2fs_int.h"
#include "c2o_abi.h"
#include "fold.h"
#include "gpt.h"
#include "sha512.h"



uint32_t c2fs_crc(uint32_t seed, uint64_t number, const uint8_t *data, size_t n, size_t field_off) {
    uint8_t num[8];
    for (int i = 0; i < 8; i++) num[i] = (uint8_t)(number >> (8 * i));
    static const uint8_t zero4[4] = { 0, 0, 0, 0 };
    uint32_t c = crc32c(seed, num, 8);
    c = crc32c(c, data, field_off);
    c = crc32c(c, zero4, 4);
    return crc32c(c, data + field_off + 4, n - field_off - 4);
}

uint64_t c2fs_name_hash(const uint8_t key[16], const char *name_key, size_t n) {
    struct sha512 s;
    uint8_t d[SHA512_DIGEST];
    sha512_init(&s);
    sha512_update(&s, key, 16);
    sha512_update(&s, name_key, n);
    sha512_final(&s, d);
    return le64(d);
}

/* ---- blocks ---- */
static int get(struct c2fs *fs, uint64_t blk, struct held *h) {
    if (blk >= fs->nblocks) return C2O_EIO;
    return fs->io.get(fs->io.ctx, blk, &h->d, &h->hold, &h->mark) ? C2O_EIO : 0;
}
static void put(struct c2fs *fs, struct held *h) { fs->io.put(fs->io.ctx, h->hold); }

/* ---- the layout every volume of L blocks has (format sections 1, 4) ---- */
/* Volume L with G descriptor blocks: 1 once G is enough (the groups need
 * no more than G blocks of descriptors, or nothing fits at all), else 0. */
static int layout_try(uint64_t L, uint64_t j, uint64_t G, struct c2fs_layout *o) {
    uint64_t g0 = 2 + G + j;
    o->G = G, o->group0 = g0, o->groups = 0;
    if (g0 + 1 >= L) return 1;                                   /* no room for anything: stop, and fail */
    uint64_t n = L - 1 - g0;
    uint64_t bpg = n < 32768 ? n : 32768;
    uint64_t ipg = bpg / 4 / 16 * 16;
    if (ipg < 16) ipg = 16;
    if (ipg > 32768) ipg = 32768;
    uint64_t T = ipg / 16;
    uint64_t groups = n / bpg + (n % bpg >= 2 + T + 1 ? 1 : 0);
    o->bpg = bpg, o->ipg = ipg, o->itable = T, o->groups = bpg >= 2 + T + 1 ? groups : 0;
    return (groups + 63) / 64 <= G;
}

int c2fs_layout(uint64_t L, struct c2fs_layout *o) {
    if (L < 512 || L > (1ull << 44)) return -1;
    uint64_t j = L / 64;
    if (j < 256) j = 256;
    if (j > 8192) j = 8192;
    if (j > L / 4) j = L / 4;
    o->jlen = j;
    /* The format's procedure (section 1) takes the smallest G that fits,
     * counting up. Whether G fits only turns from no to yes as G grows
     * (more descriptor blocks leave fewer groups), so a binary search
     * finds the same G: 2^44 blocks need about 8.4 million. */
    uint64_t lo = 1, hi = 1ull << 24;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (layout_try(L, j, mid, o)) hi = mid;
        else lo = mid + 1;
    }
    if (!layout_try(L, j, lo, o) || !o->groups) return -1;      /* nothing fits */
    return 0;
}

static uint64_t group_start(const struct c2fs *fs, uint64_t g) { return fs->sb.group0 + g * fs->sb.bpg; }
static uint64_t group_blocks(const struct c2fs *fs, uint64_t g) {
    if (g + 1 < fs->sb.groups) return fs->sb.bpg;
    uint64_t left = fs->sb.blocks - 1 - group_start(fs, g);
    return left < fs->sb.bpg ? left : fs->sb.bpg;
}

/* blk is in some group's data area (not its bitmaps or inode table). */
static int data_block(const struct c2fs *fs, uint64_t blk) {
    if (blk < fs->sb.group0) return 0;
    uint64_t g = (blk - fs->sb.group0) / fs->sb.bpg, off = (blk - fs->sb.group0) % fs->sb.bpg;
    return g < fs->sb.groups && off >= 2 + fs->sb.itable && off < group_blocks(fs, g);
}

/* blk .. blk+len-1 all in one group's data area. */
static int data_run(const struct c2fs *fs, uint64_t blk, uint64_t len) {
    if (!len || blk + len < blk || !data_block(fs, blk) || !data_block(fs, blk + len - 1)) return 0;
    return (blk - fs->sb.group0) / fs->sb.bpg == (blk + len - 1 - fs->sb.group0) / fs->sb.bpg;
}

/* ---- the superblock ---- */
#define SB_OK 0
#define SB_BAD 1          /* not a valid superblock (positive: never a C2O error) */
/* SB_OK, SB_BAD, or C2O_ENOSYS (valid, but features we lack). */
static int check_sb(struct c2fs *fs, const uint8_t *d, uint64_t at) {
    if (le32(d) != SB_MAGIC || le32(d + 4) != 1) return SB_BAD;
    uint32_t seed = crc32c(0, d + 136, 16);
    if (c2fs_crc(seed, at, d, 512, 508) != le32(d + 508)) return SB_BAD;
    struct c2fs_sb *s = &fs->sb;
    s->compat = le64(d + 8), s->rocompat = le64(d + 16), s->incompat = le64(d + 24);
    if (le32(d + 32) != C2FS_BS || le32(d + 36) != 256) return SB_BAD;
    s->blocks = le64(d + 40), s->inodes = le64(d + 48);
    s->bpg = le32(d + 56), s->ipg = le32(d + 60), s->groups = le32(d + 64), s->gdt_blocks = le32(d + 68);
    s->jstart = le64(d + 72), s->jlen = le32(d + 80), s->fold_version = le32(d + 84);
    s->root = le64(d + 88), s->orphan = le64(d + 96), s->state = le32(d + 104), s->mounts = le32(d + 108);
    s->jseq = le64(d + 112), s->jtail = le64(d + 120), s->jhead = le64(d + 128);
    mcopy(s->uuid, d + 136, 16);
    mcopy(s->hkey, d + 152, 16);
    mcopy(s->label, d + 168, 32);
    s->label[32] = 0;
    s->created = (int64_t)le64(d + 200), s->mounted = (int64_t)le64(d + 208), s->written = (int64_t)le64(d + 216);
    s->free_blocks = le64(d + 224), s->free_inodes = le64(d + 232), s->group0 = le64(d + 240);
    /* Everything follows from L: the sizes and places must be exactly the layout's. */
    struct c2fs_layout l;
    if (s->blocks != fs->nblocks || c2fs_layout(s->blocks, &l)) return SB_BAD;   /* a volume fills its partition */
    if (at != 1 && at != s->blocks - 1) return SB_BAD;
    if (s->bpg != l.bpg || s->ipg != l.ipg || s->groups != l.groups || s->gdt_blocks != l.G || s->jstart != 2 + l.G ||
        s->jlen != l.jlen || s->group0 != l.group0 || s->inodes != l.groups * l.ipg || s->root != C2FS_ROOT)
        return SB_BAD;
    s->itable = (uint32_t)l.itable;
    fs->seed = seed;
    if ((s->incompat & ~(INCOMPAT_JOURNAL | INCOMPAT_RECOVER)) || s->fold_version != 1) return C2O_ENOSYS;
    return 0;
}

static int try_sb(struct c2fs *fs, uint64_t at) {
    struct held h;
    if (get(fs, at, &h)) return SB_BAD;
    int r = check_sb(fs, h.d, at);
    put(fs, &h);
    return r;
}

int c2fs_open(struct c2fs *fs, struct c2fs_io io, uint64_t nblocks) {
    fs->io = io;
    fs->nblocks = nblocks;
    fs->used_backup = 0;
    fs->sb.blocks = nblocks;               /* get() checks against the partition until the superblock says */
    if (nblocks < 512) return C2O_EIO;
    int r = try_sb(fs, 1);
    if (r == C2O_ENOSYS) return r;             /* valid but asks for more than we have: never an older backup */
    if (r == SB_BAD) {
        fs->sb.blocks = nblocks;
        r = try_sb(fs, nblocks - 1);
        fs->used_backup = 1;
    }
    if (r == SB_BAD) return C2O_EIO;
    if (r) return r;
    if (fs->sb.jtail != fs->sb.jhead || (fs->sb.incompat & INCOMPAT_RECOVER))
        return C2O_EBUSY;                                  /* transactions to replay: a read-write mount does it */
    return 0;
}

/* ---- group descriptors ---- */
struct gd {
    uint64_t it;
    uint32_t free_blocks, free_inodes, dirs;
};

static int read_gd(struct c2fs *fs, uint64_t g, struct gd *o) {
    if (g >= fs->sb.groups) return C2O_EIO;
    struct held h;
    if (get(fs, 2 + g / 64, &h)) return C2O_EIO;
    const uint8_t *d = h.d + (g % 64) * 64;
    uint64_t gs = group_start(fs, g);
    int ok = c2fs_crc(fs->seed, g, d, 64, 60) == le32(d + 60) && le64(d) == gs && le64(d + 8) == gs + 1 &&
             le64(d + 16) == gs + 2 && le32(d + 24) == group_blocks(fs, g) &&
             group_blocks(fs, g) >= 2 + (uint64_t)fs->sb.itable + 1;
    o->it = gs + 2;
    o->free_blocks = le32(d + 28);
    o->free_inodes = le32(d + 32);
    o->dirs = le32(d + 36);
    put(fs, &h);
    return ok ? 0 : C2O_EIO;
}

int c2fs_counts(struct c2fs *fs, uint64_t *fb, uint64_t *fi) {
    *fb = *fi = 0;
    for (uint64_t g = 0; g < fs->sb.groups; g++) {
        struct gd d;
        if (read_gd(fs, g, &d)) return C2O_EIO;
        *fb += d.free_blocks;
        *fi += d.free_inodes;
    }
    return 0;
}

/* ---- inodes ---- */
int c2fs_iget(struct c2fs *fs, uint64_t ino, struct c2fs_inode *n) {
    if (ino < 2 || ino > fs->sb.inodes) return C2O_ENOENT;      /* 1 is reserved */
    uint64_t g = (ino - 1) / fs->sb.ipg, i = (ino - 1) % fs->sb.ipg;
    struct gd d;
    if (read_gd(fs, g, &d)) return C2O_EIO;
    struct held h;
    if (get(fs, d.it + i / 16, &h)) return C2O_EIO;
    const uint8_t *p = h.d + (i % 16) * 256;
    int zero = 1;
    for (int k = 0; k < 256 && zero; k++) zero = !p[k];
    int r = 0;
    if (zero) {
        r = C2O_ENOENT;                                          /* a free slot */
    } else if (le32(p) != IN_MAGIC || c2fs_crc(fs->seed, ino, p, 256, 4) != le32(p + 4) || le64(p + 8) != ino) {
        r = C2O_EIO;
    } else {
        n->ino = ino;
        n->gen = le32(p + 16);
        n->type = le16(p + 20);
        n->mode = le16(p + 22);
        n->uid = le32(p + 24), n->gid = le32(p + 28), n->flags = le32(p + 32), n->nlink = le32(p + 36);
        n->size = le64(p + 40), n->blocks = le64(p + 48);
        n->atime = (int64_t)le64(p + 56), n->mtime = (int64_t)le64(p + 64);
        n->ctime = (int64_t)le64(p + 72), n->btime = (int64_t)le64(p + 80);
        n->orphan = le64(p + 96);
        mcopy(n->area, p + 104, 152);
        if (n->type != C2O_T_FILE && n->type != C2O_T_DIR && n->type != C2O_T_LINK) r = C2O_EIO;
        else if (n->mode & ~07777u) r = C2O_EIO;
        else if (n->type == C2O_T_LINK && (!n->size || n->size > 4095 || ((n->flags & C2FS_F_INLINE) && n->size > C2FS_INLINE_MAX)))
            r = C2O_EIO;
        else if (n->type != C2O_T_LINK && (n->flags & C2FS_F_INLINE)) r = C2O_EIO;
        else if (n->type == C2O_T_DIR && n->size != le64(n->area + 16)) r = C2O_EIO;
    }
    put(fs, &h);
    return r;
}

/* ---- extents ---- */
/* A checked tree node of kind magic, depth, owner at blk: 0 (h held) or C2O_EIO. */
static int node_get(struct c2fs *fs, uint64_t blk, uint32_t magic, uint64_t owner, unsigned depth, struct held *h) {
    if (!data_block(fs, blk) || get(fs, blk, h)) return C2O_EIO;
    const uint8_t *d = h->d;
    uint16_t count = le16(d + 26);
    int ok = le32(d) == magic && le64(d + 8) == blk;
    if (ok && !(__atomic_load_n(h->mark, __ATOMIC_ACQUIRE) & MARK_NODE)) {
        ok = c2fs_crc(fs->seed, blk, d, C2FS_BS, 4) == le32(d + 4);
        /* D5 note: a writer must keep readers out while it changes a block
         * (bc_dirty zeroes the mark), or a reader that checked the old
         * bytes could set its bit after the change. */
        if (ok) __atomic_fetch_or(h->mark, MARK_NODE, __ATOMIC_RELEASE);
    }
    ok = ok && le64(d + 16) == owner && le16(d + 24) == depth && count >= 1;
    if (ok && magic == EXTN_MAGIC) ok = le16(d + 28) == (depth ? EXT_INDEX_MAX : EXT_LEAF_MAX) && count <= le16(d + 28);
    if (ok && magic == DIRN_MAGIC && depth) ok = count <= DIR_INTERNAL_MAX;
    if (!ok) {
        put(fs, h);
        return C2O_EIO;
    }
    return 0;
}

/* In count index entries (16 bytes: first, child) at e: the last whose first
 * is <= lblk, or -1; -2 if they aren't strictly increasing. */
static int pick_index(const uint8_t *e, unsigned count, uint64_t lblk) {
    int at = -1;
    for (unsigned k = 0; k < count; k++) {
        uint64_t first = le64(e + 16 * k);
        if (k && first <= le64(e + 16 * (k - 1))) return -2;
        if (first <= lblk) at = (int)k;
    }
    return at;
}

/* In count extents at e: the mapping of lblk (0: a hole), or C2O_EIO. */
static int map_extents(const struct c2fs *fs, const uint8_t *e, unsigned count, uint64_t lblk, uint64_t *pblk) {
    *pblk = 0;
    uint64_t prev_end = 0;
    for (unsigned k = 0; k < count; k++) {
        const uint8_t *x = e + 24 * k;
        uint64_t first = le64(x), phys = le64(x + 8), len = le32(x + 16);
        if (!len || len > (1u << 31) || first + len < first || (k && first < prev_end) || !data_run(fs, phys, len))
            return C2O_EIO;
        prev_end = first + len;
        if (lblk >= first && lblk < first + len) *pblk = phys + (lblk - first);
    }
    return 0;
}

int c2fs_bmap(struct c2fs *fs, const struct c2fs_inode *n, uint64_t lblk, uint64_t *pblk) {
    const uint8_t *a = n->area;
    unsigned depth = le16(a + 2), count = le16(a + 4), max = le16(a + 6);
    if (le16(a) != EX_MAGIC || depth > MAX_DEPTH || max != (depth ? ROOT_INDEX_MAX : ROOT_EXT_MAX) || count > max)
        return C2O_EIO;
    if (!depth) return map_extents(fs, a + 8, count, lblk, pblk);
    *pblk = 0;
    int at = pick_index(a + 8, count, lblk);
    if (at == -2) return C2O_EIO;
    if (at < 0) return 0;                                          /* before the first extent: a hole */
    uint64_t child = le64(a + 8 + 16 * at + 8);
    while (depth--) {
        struct held h;
        if (node_get(fs, child, EXTN_MAGIC, n->ino, depth, &h)) return C2O_EIO;
        unsigned c = le16(h.d + 26);
        int r = 0;
        if (!depth) {
            r = map_extents(fs, h.d + 32, c, lblk, pblk);
        } else {
            at = pick_index(h.d + 32, c, lblk);
            if (at == -2) r = C2O_EIO;
            else if (at < 0) depth = 0;                            /* a hole: stop */
            else child = le64(h.d + 32 + 16 * at + 8);
        }
        put(fs, &h);
        if (r) return r;
    }
    return 0;
}

static const uint8_t zeros[C2FS_BS];

long c2fs_read(struct c2fs *fs, const struct c2fs_inode *n, uint64_t off, size_t len, c2fs_copy_fn copy, void *cctx) {
    if (n->type == C2O_T_DIR) return C2O_EISDIR;
    if (off >= n->size) return 0;
    if (len > n->size - off) len = (size_t)(n->size - off);
    size_t done = 0;
    while (done < len) {
        uint64_t at = off + done, lblk = at / C2FS_BS, in = at % C2FS_BS;
        size_t take = C2FS_BS - in < len - done ? C2FS_BS - in : len - done;
        uint64_t pblk;
        int r = c2fs_bmap(fs, n, lblk, &pblk);
        if (r) return done ? (long)done : r;
        if (!pblk) {
            r = copy(cctx, done, zeros, take);
        } else {
            struct held h;
            if (get(fs, pblk, &h)) return done ? (long)done : C2O_EIO;
            r = copy(cctx, done, h.d + in, take);
            put(fs, &h);
        }
        if (r) return done ? (long)done : r;
        done += take;
    }
    return (long)done;
}

struct buf_copy {
    char *buf;
    size_t cap;
};
static int to_buf(void *c, uint64_t at, const void *src, size_t n) {
    struct buf_copy *b = c;
    if (at < b->cap) mcopy(b->buf + at, src, n < b->cap - at ? n : (size_t)(b->cap - at));
    return 0;
}

long c2fs_readlink(struct c2fs *fs, const struct c2fs_inode *n, char *buf, size_t cap) {
    if (n->type != C2O_T_LINK) return C2O_EINVAL;
    if (n->flags & C2FS_F_INLINE) {
        mcopy(buf, n->area, n->size < cap ? n->size : cap);
        return (long)n->size;
    }
    struct buf_copy b = { buf, cap };
    long r = c2fs_read(fs, n, 0, (size_t)n->size, to_buf, &b);
    return r < 0 ? r : r == (long)n->size ? r : C2O_EIO;
}

/* ---- directories ---- */

/* A leaf's layout, checked: records inside the block, keys increasing. */
static int leaf_ok(const uint8_t *d) {
    unsigned count = le16(d + 26), start = le16(d + 28);
    if (40 + 2 * count > start || start > C2FS_BS) return 0;
    struct key prev = { 0, 0 };
    unsigned bytes = 0;
    for (unsigned k = 0; k < count; k++) {
        unsigned o = le16(d + 40 + 2 * k);
        if (o < start || o + 24 > C2FS_BS) return 0;
        unsigned nl = le16(d + o + 14);
        if (!nl || nl > C2FS_NAME_MAX || o + 24 + nl > C2FS_BS) return 0;
        /* Records don't overlap: together they fit the record area (so a
         * leaf holds at most (4096 - 40) / 27 = 150 of them). */
        if ((bytes += 24 + nl) > C2FS_BS - start) return 0;
        uint16_t t = le16(d + o + 12);
        if (t != C2O_T_FILE && t != C2O_T_DIR && t != C2O_T_LINK) return 0;
        struct key kk = { le64(d + o), le32(d + o + 8) };
        if (k && !key_lt(prev, kk)) return 0;
        prev = kk;
    }
    return 1;
}

static int leaf_get(struct c2fs *fs, uint64_t blk, uint64_t owner, struct held *h) {
    if (node_get(fs, blk, DIRN_MAGIC, owner, 0, h)) return C2O_EIO;
    if (__atomic_load_n(h->mark, __ATOMIC_ACQUIRE) & MARK_LEAF) return 0;
    if (!leaf_ok(h->d)) {
        put(fs, h);
        return C2O_EIO;
    }
    __atomic_fetch_or(h->mark, MARK_LEAF, __ATOMIC_RELEASE);
    return 0;
}

static int dir_root(const struct c2fs_inode *d, uint64_t *root, unsigned *depth) {
    if (d->type != C2O_T_DIR) return C2O_ENOTDIR;
    *root = le64(d->area);
    *depth = le16(d->area + 8);
    if (*depth > MAX_DEPTH || (!*root && le64(d->area + 16))) return C2O_EIO;
    return 0;
}

/* Down to the leaf where key k would go: 0 and *leaf (0: before every key). */
static int descend(struct c2fs *fs, const struct c2fs_inode *dir, struct key k, uint64_t *leaf) {
    uint64_t blk;
    unsigned depth;
    int r = dir_root(dir, &blk, &depth);
    if (r) return r;
    while (blk && depth) {
        struct held h;
        if (node_get(fs, blk, DIRN_MAGIC, dir->ino, depth, &h)) return C2O_EIO;
        unsigned c = le16(h.d + 26);
        int at = -1;
        struct key prev = { 0, 0 };
        for (unsigned i = 0; i < c && r == 0; i++) {
            const uint8_t *e = h.d + 40 + 24 * i;
            struct key ek = { le64(e), le32(e + 8) };
            if (i && !key_lt(prev, ek)) r = C2O_EIO;
            prev = ek;
            if (!key_lt(k, ek)) at = (int)i;                     /* ek <= k */
        }
        blk = r || at < 0 ? 0 : le64(h.d + 40 + 24 * at + 16);
        put(fs, &h);
        if (r) return r;
        if (at >= 0 && !blk) return C2O_EIO;                    /* an index entry pointing nowhere */
        depth--;
    }
    *leaf = blk;
    return 0;
}

/* The leftmost leaf: down the first entry of each internal node. */
static int leftmost(struct c2fs *fs, const struct c2fs_inode *dir, uint64_t *leaf) {
    uint64_t blk;
    unsigned depth;
    int r = dir_root(dir, &blk, &depth);
    if (r) return r;
    while (blk && depth) {
        struct held h;
        if (node_get(fs, blk, DIRN_MAGIC, dir->ino, depth, &h)) return C2O_EIO;
        blk = le64(h.d + 40 + 16);
        put(fs, &h);
        if (!blk) return C2O_EIO;
        depth--;
    }
    *leaf = blk;
    return 0;
}

/* Leaves a chain may visit: never more than the directory holds, nor the volume. */
static uint64_t leaf_bound(const struct c2fs *fs, const struct c2fs_inode *dir) {
    return dir->blocks < fs->sb.blocks ? dir->blocks : fs->sb.blocks;
}

int c2fs_lookup(struct c2fs *fs, const struct c2fs_inode *dir, const char *name, size_t len, uint64_t *ino,
                uint16_t *type) {
    if (dir->type != C2O_T_DIR) return C2O_ENOTDIR;
    if (!len || len > C2FS_NAME_MAX) return C2O_ENOENT;
    int fold = (dir->flags & C2FS_F_FOLD) != 0;
    char keybuf[FOLD_OUT_MAX(C2FS_NAME_MAX)];
    const char *key = name;
    size_t klen = len;
    if (fold) {
        int f = fold_name(name, len, keybuf, sizeof keybuf);
        if (f < 0) return f == C2O_EILSEQ ? C2O_EILSEQ : C2O_ENOENT;
        key = keybuf;
        klen = (size_t)f;
    }
    struct key k = { c2fs_name_hash(fs->sb.hkey, key, klen), 0 };
    uint64_t leaf;
    int r = descend(fs, dir, k, &leaf);
    if (r) return r;
    if (!leaf) {                                                 /* below the first separator: the leftmost leaf */
        if ((r = leftmost(fs, dir, &leaf))) return r;
        if (!leaf) return C2O_ENOENT;                            /* an empty directory */
    }
    struct key last = { 0, 0 };
    int have_last = 0;
    for (uint64_t guard = 0; leaf && guard <= leaf_bound(fs, dir); guard++) {
        struct held h;
        if (leaf_get(fs, leaf, dir->ino, &h)) return C2O_EIO;
        unsigned c = le16(h.d + 26);
        int past = 0;
        /* Keys keep increasing from one leaf to the next (so a chain can't loop). */
        const uint8_t *first = h.d + le16(h.d + 40);
        struct key fk = { le64(first), le32(first + 8) };
        if (have_last && !key_lt(last, fk)) {
            put(fs, &h);
            return C2O_EIO;
        }
        const uint8_t *lastrec = h.d + le16(h.d + 40 + 2 * (c - 1));
        last.hash = le64(lastrec), last.seq = le32(lastrec + 8), have_last = 1;
        for (unsigned i = 0; i < c; i++) {
            const uint8_t *rec = h.d + le16(h.d + 40 + 2 * i);
            uint64_t hh = le64(rec);
            if (hh < k.hash) continue;
            if (hh > k.hash) {
                past = 1;
                break;
            }
            uint16_t nl = le16(rec + 14);
            const char *rn = (const char *)rec + 24;
            int same;
            if (fold) {
                same = fold_equal(rn, nl, name, len) == 1;
            } else {
                same = nl == len;
                for (size_t b = 0; same && b < len; b++) same = rn[b] == name[b];
            }
            if (same) {
                *ino = le64(rec + 16);
                *type = le16(rec + 12);
                put(fs, &h);
                return *ino >= 2 && *ino <= fs->sb.inodes ? 0 : C2O_EIO;
            }
        }
        uint64_t next = le64(h.d + 32);
        put(fs, &h);
        if (past) return C2O_ENOENT;
        leaf = next;
    }
    return leaf ? C2O_EIO : C2O_ENOENT;                          /* a chain longer than the directory: a loop */
}

/* Listing (format section 6): a position is a key. Each call finds the
 * first entry whose key is greater than the last one given, by descending
 * the tree again, so creates, deletes and splits between calls are safe. */
int c2fs_next(struct c2fs *fs, const struct c2fs_inode *dir, struct c2fs_cursor *c, char *name, uint16_t *nlen,
              uint64_t *ino, uint16_t *type) {
    if (c->done) return 0;
    uint64_t root, leaf;
    unsigned depth;
    int r = dir_root(dir, &root, &depth);
    if (r) return r;
    if (!root) {
        c->done = 1;
        return 0;
    }
    struct key last = { c->last_hash, c->last_seq };
    if (!c->have_last) r = leftmost(fs, dir, &leaf);
    else if (!(r = descend(fs, dir, last, &leaf)) && !leaf) r = leftmost(fs, dir, &leaf);
    if (r) return r;
    for (uint64_t guard = 0; leaf && guard <= leaf_bound(fs, dir); guard++) {
        struct held h;
        if (leaf_get(fs, leaf, dir->ino, &h)) return C2O_EIO;
        unsigned count = le16(h.d + 26);
        for (unsigned i = 0; i < count; i++) {
            const uint8_t *rec = h.d + le16(h.d + 40 + 2 * i);
            struct key k = { le64(rec), le32(rec + 8) };
            if (c->have_last && !key_lt(last, k)) continue;
            uint64_t n = le64(rec + 16);
            if (n < 2 || n > fs->sb.inodes) {
                put(fs, &h);
                return C2O_EIO;
            }
            *nlen = le16(rec + 14);
            mcopy(name, rec + 24, *nlen);
            name[*nlen] = 0;
            *ino = n;
            *type = le16(rec + 12);
            put(fs, &h);
            c->last_hash = k.hash, c->last_seq = k.seq, c->have_last = 1;   /* only once the entry is good */
            return 1;
        }
        uint64_t next = le64(h.d + 32);
        /* The next leaf's keys must be greater than this one's (so a chain can't loop). */
        const uint8_t *lr = h.d + le16(h.d + 40 + 2 * (count - 1));
        struct key lk = { le64(lr), le32(lr + 8) };
        put(fs, &h);
        if (next) {
            struct held n2;
            if (leaf_get(fs, next, dir->ino, &n2)) return C2O_EIO;
            const uint8_t *fr = n2.d + le16(n2.d + 40);
            struct key fk = { le64(fr), le32(fr + 8) };
            put(fs, &n2);
            if (!key_lt(lk, fk)) return C2O_EIO;
        }
        if (next && ++c->seen > leaf_bound(fs, dir)) return C2O_EIO;   /* more leaves than the directory holds */
        leaf = next;
    }
    if (leaf) return C2O_EIO;
    c->done = 1;
    return 0;
}

/* ---- for the writer and fsck (c2fs_int.h) ---- */
int c2fs_i_get(struct c2fs *fs, uint64_t blk, struct held *h) { return get(fs, blk, h); }
void c2fs_i_put(struct c2fs *fs, struct held *h) { put(fs, h); }
uint64_t c2fs_i_group_start(const struct c2fs *fs, uint64_t g) { return group_start(fs, g); }
uint64_t c2fs_i_group_blocks(const struct c2fs *fs, uint64_t g) { return group_blocks(fs, g); }
int c2fs_i_data_block(const struct c2fs *fs, uint64_t blk) { return data_block(fs, blk); }
int c2fs_i_data_run(const struct c2fs *fs, uint64_t blk, uint64_t len) { return data_run(fs, blk, len); }
int c2fs_i_node_get(struct c2fs *fs, uint64_t blk, uint32_t magic, uint64_t owner, unsigned depth, struct held *h) {
    return node_get(fs, blk, magic, owner, depth, h);
}
int c2fs_i_leaf_get(struct c2fs *fs, uint64_t blk, uint64_t owner, struct held *h) { return leaf_get(fs, blk, owner, h); }
int c2fs_i_leaf_ok(const uint8_t *d) { return leaf_ok(d); }
int c2fs_i_dir_root(const struct c2fs_inode *d, uint64_t *root, unsigned *depth) { return dir_root(d, root, depth); }
int c2fs_i_gd(struct c2fs *fs, uint64_t g, uint32_t *free_blocks, uint32_t *free_inodes, uint32_t *dirs) {
    struct gd d;
    int r = read_gd(fs, g, &d);
    if (r) return r;
    *free_blocks = d.free_blocks, *free_inodes = d.free_inodes, *dirs = d.dirs;
    return 0;
}
int c2fs_i_check_sb(struct c2fs *fs, const uint8_t *d, uint64_t at) { return check_sb(fs, d, at); }
int c2fs_i_name_key(struct c2fs *fs, const struct c2fs_inode *dir, const char *name, size_t len, uint64_t *hash) {
    if (!len || len > C2FS_NAME_MAX) return C2O_ENOENT;
    if (!(dir->flags & C2FS_F_FOLD)) {
        *hash = c2fs_name_hash(fs->sb.hkey, name, len);
        return 0;
    }
    char keybuf[FOLD_OUT_MAX(C2FS_NAME_MAX)];
    int f = fold_name(name, len, keybuf, sizeof keybuf);
    if (f < 0) return f == C2O_EILSEQ ? C2O_EILSEQ : C2O_ENOENT;
    *hash = c2fs_name_hash(fs->sb.hkey, keybuf, (size_t)f);
    return 0;
}
