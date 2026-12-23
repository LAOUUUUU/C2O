/* c2fs's writer (disk lane D5, decision 027): allocation, inodes,
 * extents, the directory B+tree, the orphan list and the operations,
 * every change inside a journal transaction (c2fs_journal.c). Each
 * operation is one or more handles: c2j_begin reserves room in the
 * running transaction, and nothing in a handle can fail for want of
 * space (blocks are reserved first), so a transaction never holds half
 * an operation. A failure of the device or of a check turns the volume
 * read-only and the running transaction is never committed. Our own code. */
#define C2FS_WRITER
#include "c2fs_int.h"
#include "c2o_abi.h"
#include "fold.h"
#include "gpt.h"                  /* crc32c */

#define CR_DIR (2 * (MAX_DEPTH + 1) + 3)   /* a directory change: path nodes, splits, a new root, the leaf before */
#define CR_INODE 3                         /* an inode: its table block, a bitmap, a descriptor block */
#define CHUNK 256                          /* file blocks written per handle */
#define RUNS 8                             /* runs allocated or freed per handle */
#define FILE_MAX (1ull << 44)              /* bytes */

static void *zalloc(struct c2w *w, size_t n) { return w->env.alloc(w->env.ctx, n); }
static void zfree(struct c2w *w, void *p) {
    if (p) w->env.free(w->env.ctx, p);
}
static int64_t now(struct c2w *w) { return w->env.now(w->env.ctx); }
static int bad(struct c2w *w) {
    c2j_fail(w);
    return C2O_EIO;
}

struct c2fs *c2w_fs(struct c2w *w) { return &w->fs; }
int c2w_readonly(struct c2w *w) { return w->ro; }
int c2w_failed(struct c2w *w) { return w->ro && !w->shut; }
int c2w_fsync(struct c2w *w) {
    if (w->ro) return w->shut ? 0 : C2O_EIO;            /* failed: what was asked for may be lost */
    return c2w_sync(w);
}
void c2w_stats(struct c2w *w, struct c2w_stats *s) {
    *s = w->st;
    s->running = w->ntx;
}
void c2w_counts(struct c2w *w, uint64_t *fb, uint64_t *fi) {
    *fb = w->free_b;
    *fi = w->free_i;
}

/* ---- blocks for change ---- */

/* Block blk held for change (read first). */
static int mget(struct c2w *w, uint64_t blk, struct bbuf **b) {
    if (bc_get(w->c, blk, 1, b)) return bad(w);
    return 0;
}
/* Done changing it: into the transaction, given back. */
static int mput(struct c2w *w, struct bbuf *b) {
    int r = c2j_add(w, b);
    bc_put(w->c, b);
    return r;
}

/* ---- group descriptors and bitmaps ---- */

static int gd_store(struct c2w *w, uint64_t g, uint32_t bcrc, uint32_t icrc, int which) {
    struct bbuf *b;
    if (mget(w, 2 + g / 64, &b)) return C2O_EIO;
    uint8_t *d = b->data + (g % 64) * 64;
    st32(d + 28, w->gfree_b[g]);
    st32(d + 32, w->gfree_i[g]);
    st32(d + 36, w->gdirs[g]);
    if (which & 1) st32(d + 40, bcrc);
    if (which & 2) st32(d + 44, icrc);
    st32(d + 60, c2j_crc(w, g, d, 64, 60));
    return mput(w, b);
}

static int busy_test(struct c2w *w, uint64_t g, uint32_t i) {
    return w->busy[g] && (w->busy[g][i / 8] >> (i % 8) & 1);
}

/* Set or clear n bits from i in group g's block (ino = 0) or inode (1) bitmap. */
static int bits(struct c2w *w, uint64_t g, int ino, uint32_t i, uint32_t n, int set) {
    uint64_t gs = c2fs_i_group_start(&w->fs, g);
    struct bbuf *b;
    if (mget(w, gs + (uint64_t)ino, &b)) return C2O_EIO;
    for (uint32_t k = i; k < i + n; k++) {
        uint8_t m = (uint8_t)(1u << (k % 8));
        if (!!(b->data[k / 8] & m) == set) {             /* already so: the bitmap disagrees with us */
            bc_put(w->c, b);
            return bad(w);
        }
        b->data[k / 8] ^= m;
    }
    uint8_t num[8];
    st64(num, gs + (uint64_t)ino);
    uint32_t crc = crc32c(crc32c(w->fs.seed, num, 8), b->data, C2FS_BS);   /* a bitmap has no field of its own */
    int r = mput(w, b);
    if (r) return r;
    if (ino) {
        w->gfree_i[g] = set ? w->gfree_i[g] - n : w->gfree_i[g] + n;
        w->free_i = set ? w->free_i - n : w->free_i + n;
    } else {
        w->gfree_b[g] = set ? w->gfree_b[g] - n : w->gfree_b[g] + n;
        w->free_b = set ? w->free_b - n : w->free_b + n;
    }
    return gd_store(w, g, crc, crc, ino ? 2 : 1);
}

/* Blocks allocatable now (free and not freed since the last checkpoint). */
static uint64_t avail(struct c2w *w) { return w->free_b - w->nbusy; }

/* n blocks can be had in this handle: 0, or C2O_ENOSPC. Called before the handle changes anything. */
static int reserve(struct c2w *w, uint64_t n) {
    if (avail(w) >= n) return 0;
    if (w->nbusy) {
        int r = c2j_checkpoint(w);
        if (r) return r;
    }
    return avail(w) >= n ? 0 : C2O_ENOSPC;
}

static uint64_t data_start(struct c2w *w, uint64_t g) {
    return c2fs_i_group_start(&w->fs, g) + 2 + w->fs.sb.itable;
}

/* Up to want blocks in one run, near goal: 0 and *start, *got (>= 1); C2O_ENOSPC; C2O_EIO. */
static int alloc_run(struct c2w *w, uint64_t goal, uint32_t want, uint64_t *start, uint32_t *got) {
    const struct c2fs_sb *s = &w->fs.sb;
    uint64_t g0 = 0;
    if (goal >= s->group0) g0 = (goal - s->group0) / s->bpg;
    if (g0 >= s->groups) g0 = 0, goal = 0;
    for (uint64_t k = 0; k <= s->groups; k++) {
        uint64_t g = (g0 + k) % s->groups;
        if (!w->gfree_b[g]) continue;
        uint64_t gs = c2fs_i_group_start(&w->fs, g);
        uint32_t nb = (uint32_t)c2fs_i_group_blocks(&w->fs, g);
        uint32_t from = 2 + s->itable;
        if (k == 0 && goal > gs + from && goal < gs + nb) from = (uint32_t)(goal - gs);
        struct bbuf *b;
        if (mget(w, gs, &b)) return C2O_EIO;
        for (int pass = 0; pass < 2; pass++) {
            uint32_t lo = pass ? 2 + s->itable : from, hi = pass ? from : nb;
            for (uint32_t i = lo; i < hi; i++) {
                if (b->data[i / 8] == 0xff && !(i % 8)) {
                    i += 7;
                    continue;
                }
                if (b->data[i / 8] >> (i % 8) & 1 || busy_test(w, g, i)) continue;
                uint32_t n = 1;
                while (n < want && i + n < nb && !(b->data[(i + n) / 8] >> ((i + n) % 8) & 1) && !busy_test(w, g, i + n))
                    n++;
                bc_put(w->c, b);
                int r = bits(w, g, 0, i, n, 1);
                if (r) return r;
                *start = gs + i;
                *got = n;
                return 0;
            }
        }
        bc_put(w->c, b);
    }
    return C2O_ENOSPC;
}

static int alloc1(struct c2w *w, uint64_t goal, uint64_t *blk) {
    uint32_t got;
    return alloc_run(w, goal, 1, blk, &got);
}

/* Free a run (inside one group): its bits clear now, the blocks reusable after the next checkpoint. */
static int free_run(struct c2w *w, uint64_t start, uint32_t n) {
    const struct c2fs_sb *s = &w->fs.sb;
    if (!c2fs_i_data_run(&w->fs, start, n)) return bad(w);
    uint64_t g = (start - s->group0) / s->bpg;
    uint32_t i = (uint32_t)(start - c2fs_i_group_start(&w->fs, g));
    if (!w->busy[g] && !(w->busy[g] = zalloc(w, C2FS_BS))) return bad(w);   /* can't remember them */
    int r = bits(w, g, 0, i, n, 0);
    if (r) return r;
    for (uint32_t k = i; k < i + n; k++) w->busy[g][k / 8] |= (uint8_t)(1u << (k % 8));
    w->nbusy += n;
    return 0;
}

/* ---- inodes ---- */

static uint64_t ino_group(struct c2w *w, uint64_t ino) { return (ino - 1) / w->fs.sb.ipg; }

static int inode_store(struct c2w *w, struct c2ino *ip) {
    const struct c2fs_inode *n = &ip->in;
    uint64_t g = ino_group(w, n->ino), i = (n->ino - 1) % w->fs.sb.ipg;
    struct bbuf *b;
    if (mget(w, c2fs_i_group_start(&w->fs, g) + 2 + i / 16, &b)) return C2O_EIO;
    uint8_t *p = b->data + (i % 16) * 256;
    mzero(p, 256);
    st32(p, IN_MAGIC);
    st64(p + 8, n->ino);
    st32(p + 16, n->gen);
    st16(p + 20, n->type);
    st16(p + 22, n->mode);
    st32(p + 24, n->uid);
    st32(p + 28, n->gid);
    st32(p + 32, n->flags);
    st32(p + 36, n->nlink);
    st64(p + 40, n->size);
    st64(p + 48, n->blocks);
    st64(p + 56, (uint64_t)n->atime);
    st64(p + 64, (uint64_t)n->mtime);
    st64(p + 72, (uint64_t)n->ctime);
    st64(p + 80, (uint64_t)n->btime);
    st64(p + 96, n->orphan);
    mcopy(p + 104, n->area, 152);
    st32(p + 4, c2j_crc(w, n->ino, p, 256, 4));
    return mput(w, b);
}

/* A free inode near group g0: 0 and *ino, C2O_ENOSPC, C2O_EIO. */
static int ialloc(struct c2w *w, uint64_t g0, int dir, uint64_t *ino) {
    const struct c2fs_sb *s = &w->fs.sb;
    for (uint64_t k = 0; k < s->groups; k++) {
        uint64_t g = (g0 + k) % s->groups;
        if (!w->gfree_i[g]) continue;
        struct bbuf *b;
        if (mget(w, c2fs_i_group_start(&w->fs, g) + 1, &b)) return C2O_EIO;
        for (uint32_t i = 0; i < s->ipg; i++) {
            if (b->data[i / 8] >> (i % 8) & 1) continue;
            uint64_t n = g * s->ipg + i + 1;
            if (n < 2) continue;                                  /* inode 1 is reserved */
            bc_put(w->c, b);
            if (dir) w->gdirs[g]++;
            int r = bits(w, g, 1, i, 1, 1);
            if (r) return r;
            *ino = n;
            return 0;
        }
        bc_put(w->c, b);
        return bad(w);                                            /* the count said one was free */
    }
    return C2O_ENOSPC;
}

static int ifree(struct c2w *w, struct c2ino *ip) {
    uint64_t ino = ip->in.ino, g = ino_group(w, ino), i = (ino - 1) % w->fs.sb.ipg;
    struct bbuf *b;
    if (mget(w, c2fs_i_group_start(&w->fs, g) + 2 + i / 16, &b)) return C2O_EIO;
    mzero(b->data + (i % 16) * 256, 256);
    int r = mput(w, b);
    if (r) return r;
    if (ip->in.type == C2O_T_DIR) w->gdirs[g]--;
    return bits(w, g, 1, (uint32_t)i, 1, 0);
}

static uint32_t ihash(uint64_t ino) { return (uint32_t)(ino * 0x9E3779B97F4A7C15ull >> 56) % IHASH; }

static struct c2ino *icache_find(struct c2w *w, uint64_t ino) {
    for (struct c2ino *p = w->ihash[ihash(ino)]; p; p = p->hnext)
        if (p->in.ino == ino) return p;
    return 0;
}

static void icache_drop(struct c2w *w, struct c2ino *ip) {
    struct c2ino **pp = &w->ihash[ihash(ip->in.ino)];
    while (*pp != ip) pp = &(*pp)->hnext;
    *pp = ip->hnext;
    zfree(w, ip->ext);
    zfree(w, ip->tree);
    zfree(w, ip);
}

static struct c2ino *icache_new(struct c2w *w, const struct c2fs_inode *in) {
    struct c2ino *ip = zalloc(w, sizeof *ip);
    if (!ip) return 0;
    ip->in = *in;
    ip->refs = 1;
    uint32_t h = ihash(in->ino);
    ip->hnext = w->ihash[h];
    w->ihash[h] = ip;
    return ip;
}

int c2w_iget(struct c2w *w, uint64_t ino, struct c2ino **out) {
    struct c2ino *ip = icache_find(w, ino);
    if (ip) {
        ip->refs++;
        *out = ip;
        return 0;
    }
    struct c2fs_inode in;
    int r = c2fs_iget(&w->fs, ino, &in);
    if (r) return r;
    if (!(ip = icache_new(w, &in))) return C2O_ENOMEM;
    *out = ip;
    return 0;
}

void c2w_ihold(struct c2ino *ip) { ip->refs++; }

/* Not iget and iput: the last put of an inode with no names frees it, and a
 * damaged directory may name one. */
int c2w_peek(struct c2w *w, uint64_t ino, struct c2fs_inode *out) {
    struct c2ino *ip = icache_find(w, ino);
    if (!ip) return c2fs_iget(&w->fs, ino, out);
    *out = ip->in;
    return 0;
}

/* ---- extents ---- */

static int ext_grow(struct c2w *w, struct c2ino *ip, uint32_t need) {
    if (need <= ip->ext_cap) return 0;
    uint32_t cap = ip->ext_cap ? ip->ext_cap : 8;
    while (cap < need) cap *= 2;
    struct c2ext *e = zalloc(w, cap * sizeof *e);
    if (!e) return C2O_ENOMEM;
    if (ip->next) mcopy(e, ip->ext, ip->next * sizeof *e);
    zfree(w, ip->ext);
    ip->ext = e;
    ip->ext_cap = cap;
    return 0;
}

static int tree_add(struct c2w *w, struct c2ino *ip, uint64_t blk) {
    if (ip->ntree == ip->tree_cap) {
        uint32_t cap = ip->tree_cap ? ip->tree_cap * 2 : 4;
        uint64_t *t = zalloc(w, cap * sizeof *t);
        if (!t) return C2O_ENOMEM;
        if (ip->ntree) mcopy(t, ip->tree, ip->ntree * sizeof *t);
        zfree(w, ip->tree);
        ip->tree = t;
        ip->tree_cap = cap;
    }
    ip->tree[ip->ntree++] = blk;
    return 0;
}

static int ext_push(struct c2w *w, struct c2ino *ip, const uint8_t *e) {
    uint64_t lb = le64(e), pb = le64(e + 8);
    uint32_t len = le32(e + 16);
    if (!len || len > (1u << 31) || !c2fs_i_data_run(&w->fs, pb, len)) return C2O_EIO;
    if (ip->next && lb < ip->ext[ip->next - 1].lblk + ip->ext[ip->next - 1].len) return C2O_EIO;
    if (lb + len < lb) return C2O_EIO;
    if (ext_grow(w, ip, ip->next + 1)) return C2O_ENOMEM;
    ip->ext[ip->next++] = (struct c2ext){ lb, pb, len };
    return 0;
}

static int ext_walk(struct c2w *w, struct c2ino *ip, const uint8_t *ent, unsigned count, unsigned depth) {
    for (unsigned k = 0; k < count; k++) {
        if (!depth) {
            int r = ext_push(w, ip, ent + 24 * k);
            if (r) return r;
            continue;
        }
        uint64_t child = le64(ent + 16 * k + 8);
        struct held h;
        if (c2fs_i_node_get(&w->fs, child, EXTN_MAGIC, ip->in.ino, depth - 1, &h)) return C2O_EIO;
        int r = tree_add(w, ip, child);
        if (!r) {
            /* Copy the entries out: the walk below may need the cache's other buffers. */
            unsigned c = le16(h.d + 26);
            uint8_t *copy = zalloc(w, C2FS_BS);
            if (!copy) r = C2O_ENOMEM;
            else {
                mcopy(copy, h.d, C2FS_BS);
                c2fs_i_put(&w->fs, &h);
                r = ext_walk(w, ip, copy + 32, c, depth - 1);
                zfree(w, copy);
                if (r) return r;
                continue;
            }
        }
        c2fs_i_put(&w->fs, &h);
        return r;
    }
    return 0;
}

static int ext_load(struct c2w *w, struct c2ino *ip) {
    if (ip->ext_loaded) return 0;
    ip->next = ip->ntree = 0;
    if (ip->in.type == C2O_T_LINK && (ip->in.flags & C2FS_F_INLINE)) {
        ip->ext_loaded = 1;
        return 0;
    }
    const uint8_t *a = ip->in.area;
    unsigned depth = le16(a + 2), count = le16(a + 4), max = le16(a + 6);
    if (le16(a) != EX_MAGIC || depth > MAX_DEPTH || max != (depth ? ROOT_INDEX_MAX : ROOT_EXT_MAX) || count > max)
        return bad(w);
    int r = ext_walk(w, ip, a + 8, count, depth);
    if (r == C2O_EIO) return bad(w);
    if (r) return r;
    ip->ext_loaded = 1;
    return 0;
}

/* The extent holding lblk, or the first after it: its index (next if none). */
static uint32_t ext_at(struct c2ino *ip, uint64_t lblk) {
    uint32_t lo = 0, hi = ip->next;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (ip->ext[mid].lblk + ip->ext[mid].len <= lblk) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* Map file blocks lblk.. to pblk.. (a hole before). */
static int ext_insert(struct c2w *w, struct c2ino *ip, uint64_t lblk, uint64_t pblk, uint32_t len) {
    uint32_t i = ext_at(ip, lblk);
    if (i > 0) {
        struct c2ext *p = &ip->ext[i - 1];
        if (p->lblk + p->len == lblk && p->pblk + p->len == pblk && (uint64_t)p->len + len <= (1u << 31)) {
            p->len += len;
            if (i < ip->next) {                               /* now touching the next one too? */
                struct c2ext *q = &ip->ext[i];
                if (p->lblk + p->len == q->lblk && p->pblk + p->len == q->pblk && (uint64_t)p->len + q->len <= (1u << 31)) {
                    p->len += q->len;
                    for (uint32_t k = i; k + 1 < ip->next; k++) ip->ext[k] = ip->ext[k + 1];
                    ip->next--;
                }
            }
            return 0;
        }
    }
    if (i < ip->next) {
        struct c2ext *q = &ip->ext[i];
        if (lblk + len == q->lblk && pblk + len == q->pblk && (uint64_t)q->len + len <= (1u << 31)) {
            q->lblk = lblk, q->pblk = pblk, q->len += len;
            return 0;
        }
    }
    if (ext_grow(w, ip, ip->next + 1)) return C2O_ENOMEM;
    for (uint32_t k = ip->next; k > i; k--) ip->ext[k] = ip->ext[k - 1];
    ip->ext[i] = (struct c2ext){ lblk, pblk, len };
    ip->next++;
    return 0;
}

static uint64_t ext_data_blocks(struct c2ino *ip) {
    uint64_t n = 0;
    for (uint32_t i = 0; i < ip->next; i++) n += ip->ext[i].len;
    return n;
}

/* The tree's shape for n extents: nodes per level (leaves first); levels. */
static unsigned ext_shape(uint32_t n, uint32_t *per) {
    if (n <= ROOT_EXT_MAX) return 0;
    unsigned lv = 0;
    uint32_t c = (n + EXT_LEAF_MAX - 1) / EXT_LEAF_MAX;
    per[lv++] = c;
    while (c > ROOT_INDEX_MAX) {
        c = (c + EXT_INDEX_MAX - 1) / EXT_INDEX_MAX;
        per[lv++] = c;
    }
    return lv;
}

/* Tree blocks the map needs (to reserve and give credits for). */
static uint32_t ext_tree_need(uint32_t n) {
    uint32_t per[MAX_DEPTH + 1], t = 0;
    unsigned lv = ext_shape(n, per);
    for (unsigned k = 0; k < lv; k++) t += per[k];
    return t;
}

static uint64_t ext_first(struct c2ino *ip, unsigned lv, uint32_t node) {
    uint64_t idx = node;
    for (unsigned k = 0; k < lv; k++) idx *= EXT_INDEX_MAX;
    return ip->ext[idx * EXT_LEAF_MAX].lblk;
}

/* Write the map back: in the inode for up to 6 extents, else a tree
 * reusing the blocks it had. Nodes whose bytes don't change aren't
 * rewritten. Sets in.area and in.blocks (the caller stores the inode). */
static int ext_store(struct c2w *w, struct c2ino *ip) {
    uint32_t per[MAX_DEPTH + 1];
    unsigned lv = ext_shape(ip->next, per);
    if (lv > MAX_DEPTH) return bad(w);
    uint32_t total = 0;
    for (unsigned k = 0; k < lv; k++) total += per[k];
    uint32_t had = ip->ntree;
    while (ip->ntree < total) {
        uint64_t b, goal = ip->next ? ip->ext[0].pblk : 0;
        int r = alloc1(w, goal, &b);
        if (r) return r == C2O_ENOSPC ? bad(w) : r;      /* reserved: can't happen */
        if ((r = tree_add(w, ip, b))) return r;
    }
    while (ip->ntree > total) {
        int r = free_run(w, ip->tree[ip->ntree - 1], 1);
        if (r) return r;
        ip->ntree--;
        if (had > ip->ntree) had = ip->ntree;
    }
    uint8_t *a = ip->in.area;
    mzero(a, 152);
    st16(a, EX_MAGIC);
    st16(a + 2, (uint16_t)lv);
    if (!lv) {
        st16(a + 4, (uint16_t)ip->next);
        st16(a + 6, ROOT_EXT_MAX);
        for (uint32_t i = 0; i < ip->next; i++) {
            st64(a + 8 + 24 * i, ip->ext[i].lblk);
            st64(a + 8 + 24 * i + 8, ip->ext[i].pblk);
            st32(a + 8 + 24 * i + 16, ip->ext[i].len);
        }
    } else {
        uint32_t base = 0;
        uint8_t *img = w->scratch[0];
        for (unsigned l = 0; l < lv; l++) {
            uint32_t below = l ? per[l - 1] : ip->next, maxe = l ? EXT_INDEX_MAX : EXT_LEAF_MAX;
            uint32_t lbase = l ? base - per[l - 1] : 0;   /* the first block of the level below */
            for (uint32_t j = 0; j < per[l]; j++) {
                uint64_t blk = ip->tree[base + j];
                uint32_t first = j * maxe, cnt = below - first < maxe ? below - first : maxe;
                mzero(img, C2FS_BS);
                st32(img, EXTN_MAGIC);
                st64(img + 8, blk);
                st64(img + 16, ip->in.ino);
                st16(img + 24, (uint16_t)l);
                st16(img + 26, (uint16_t)cnt);
                st16(img + 28, (uint16_t)maxe);
                for (uint32_t k = 0; k < cnt; k++) {
                    if (!l) {
                        const struct c2ext *e = &ip->ext[first + k];
                        st64(img + 32 + 24 * k, e->lblk);
                        st64(img + 32 + 24 * k + 8, e->pblk);
                        st32(img + 32 + 24 * k + 16, e->len);
                    } else {
                        st64(img + 32 + 16 * k, ext_first(ip, l - 1, first + k));
                        st64(img + 32 + 16 * k + 8, ip->tree[lbase + first + k]);
                    }
                }
                st32(img + 4, c2j_crc(w, blk, img, C2FS_BS, 4));
                struct bbuf *b;
                int old = base + j < had;
                if (bc_get(w->c, blk, old, &b)) return bad(w);
                int same = old;
                for (int k = 0; same && k < C2FS_BS; k++) same = b->data[k] == img[k];
                if (same) {
                    bc_put(w->c, b);
                    continue;
                }
                mcopy(b->data, img, C2FS_BS);
                int r = mput(w, b);
                if (r) return r;
            }
            base += per[l];
        }
        uint32_t top = lv - 1, tbase = total - per[top];
        st16(a + 4, (uint16_t)per[top]);
        st16(a + 6, ROOT_INDEX_MAX);
        for (uint32_t k = 0; k < per[top]; k++) {
            st64(a + 8 + 16 * k, ext_first(ip, top, k));
            st64(a + 8 + 16 * k + 8, ip->tree[tbase + k]);
        }
    }
    ip->in.blocks = ext_data_blocks(ip) + total;
    return 0;
}

/* Free file blocks from keep on, at most RUNS runs: 1 if more remain, 0 when done, or an error. */
static int ext_cut(struct c2w *w, struct c2ino *ip, uint64_t keep) {
    for (int runs = 0; ip->next; runs++) {
        struct c2ext *e = &ip->ext[ip->next - 1];
        if (e->lblk + e->len <= keep) return 0;
        if (runs == RUNS) return 1;
        uint32_t drop = e->lblk >= keep ? e->len : (uint32_t)(e->lblk + e->len - keep);
        int r = free_run(w, e->pblk + e->len - drop, drop);
        if (r) return r;
        e->len -= drop;
        if (!e->len) ip->next--;
    }
    return 0;
}

static uint64_t droot_of(const struct c2ino *d) { return le64(d->in.area); }

/* ---- the orphan list ---- */

static int orphan_add(struct c2w *w, struct c2ino *ip) {
    if (ip->on_orphan) return inode_store(w, ip);
    ip->in.orphan = w->fs.sb.orphan;
    w->fs.sb.orphan = ip->in.ino;
    ip->on_orphan = 1;
    int r = inode_store(w, ip);
    return r ? r : c2j_sb_dirty(w);
}

static int orphan_del(struct c2w *w, struct c2ino *ip) {
    if (!ip->on_orphan) return 0;
    uint64_t ino = ip->in.ino;
    if (w->fs.sb.orphan == ino) {
        w->fs.sb.orphan = ip->in.orphan;
        int r = c2j_sb_dirty(w);
        if (r) return r;
    } else {
        /* Every inode on the list is in memory (held open, or being freed). */
        uint64_t o = w->fs.sb.orphan;
        struct c2ino *p = 0;
        for (uint64_t steps = 0; o && steps <= w->fs.sb.inodes; steps++) {
            p = icache_find(w, o);
            if (!p) return bad(w);
            if (p->in.orphan == ino) break;
            o = p->in.orphan;
        }
        if (!p || p->in.orphan != ino) return bad(w);
        p->in.orphan = ip->in.orphan;
        int r = inode_store(w, p);
        if (r) return r;
    }
    ip->in.orphan = 0;
    ip->on_orphan = 0;
    return inode_store(w, ip);
}

/* Drop every block past the size, a handle at a time; the inode is on the
 * orphan list while more than one handle is needed. Then free it if it
 * has no names. */
static int shrink(struct c2w *w, struct c2ino *ip, int release) {
    int r;
    if (ip->in.type == C2O_T_DIR || (ip->in.type == C2O_T_LINK && (ip->in.flags & C2FS_F_INLINE))) {
        /* No blocks (a directory is freed only empty). */
        if (ip->in.type == C2O_T_DIR && droot_of(ip)) return bad(w);
        if ((r = c2j_begin(w, 3 * CR_INODE + 1)) || (r = orphan_del(w, ip))) return r;
        return release ? ifree(w, ip) : 0;
    }
    if ((r = ext_load(w, ip))) return r;
    uint64_t keep = (ip->in.size + C2FS_BS - 1) / C2FS_BS;
    if (ip->in.type == C2O_T_LINK) keep = (ip->in.flags & C2FS_F_INLINE) ? 0 : 1;
    if (release) keep = 0;
    for (;;) {
        if ((r = c2j_begin(w, 2 * RUNS + ip->ntree + 2 * CR_INODE + 2))) return r;
        int more = ext_cut(w, ip, keep);
        if (more < 0) return more;
        if ((r = ext_store(w, ip))) return r;
        if (more && (r = orphan_add(w, ip))) return r;
        if (!more) {
            if (release) {
                if ((r = orphan_del(w, ip))) return r;
                return ifree(w, ip);
            }
            if ((r = orphan_del(w, ip))) return r;
        }
        if ((r = inode_store(w, ip))) return r;
        if (!more) return 0;
    }
}

void c2w_iput(struct c2w *w, struct c2ino *ip) {
    if (--ip->refs) return;
    if (!ip->in.nlink && !w->ro) {
        if (shrink(w, ip, 1)) c2j_fail(w);
        w->st.orphans_done++;
    }
    icache_drop(w, ip);
}

/* ---- directories ---- */

struct dpath {
    unsigned depth;
    uint64_t blk[MAX_DEPTH + 1];
    unsigned idx[MAX_DEPTH + 1];
};

static uint64_t droot(const struct c2ino *d) { return le64(d->in.area); }
static unsigned ddepth(const struct c2ino *d) { return le16(d->in.area + 8); }
static uint64_t dentries(const struct c2ino *d) { return le64(d->in.area + 16); }
static uint64_t dparent(const struct c2ino *d) { return le64(d->in.area + 24); }
static void dset(struct c2ino *d, uint64_t root, unsigned depth, uint64_t entries) {
    st64(d->in.area, root);
    st16(d->in.area + 8, (uint16_t)depth);
    st64(d->in.area + 16, entries);
    d->in.size = entries;
}

static struct key ikey(const uint8_t *e) { return (struct key){ le64(e), le32(e + 8) }; }

/* The path to the leaf where k is or would go (the root must not be 0). */
static int dfind(struct c2w *w, struct c2ino *d, struct key k, struct dpath *p) {
    unsigned D = ddepth(d);
    if (D > MAX_DEPTH) return bad(w);
    uint64_t blk = droot(d);
    p->depth = D;
    for (unsigned l = 0; l < D; l++) {
        struct held h;
        if (c2fs_i_node_get(&w->fs, blk, DIRN_MAGIC, d->in.ino, D - l, &h)) return bad(w);
        unsigned cnt = le16(h.d + 26), i = 0;
        while (i + 1 < cnt && !key_lt(k, ikey(h.d + 40 + 24 * (i + 1)))) i++;
        p->blk[l] = blk;
        p->idx[l] = i;
        blk = le64(h.d + 40 + 24 * i + 16);
        c2fs_i_put(&w->fs, &h);
    }
    p->blk[D] = blk;
    struct held h;
    if (c2fs_i_leaf_get(&w->fs, blk, d->in.ino, &h)) return bad(w);
    c2fs_i_put(&w->fs, &h);
    return 0;
}

struct lrec {
    const uint8_t *p;
    uint16_t len;
};
#define LREC_MAX 160                    /* leaf_ok allows 150, one more while adding */

/* A leaf's records (pointing into its copy img). */
static unsigned ldecode(const uint8_t *img, struct lrec *r) {
    unsigned n = le16(img + 26);
    if (n >= LREC_MAX) n = 0;                            /* leaf_ok allows 150: never reached */
    for (unsigned i = 0; i < n; i++) {
        r[i].p = img + le16(img + 40 + 2 * i);
        r[i].len = (uint16_t)(24 + le16(r[i].p + 14));
    }
    return n;
}

static size_t lbytes(const struct lrec *r, unsigned n) {
    size_t t = 40 + 2u * n;
    for (unsigned i = 0; i < n; i++) t += r[i].len;
    return t;
}

/* A leaf packed into out: 0, or -1 if the records don't fit. */
static int lpack(struct c2w *w, uint8_t *out, uint64_t blk, uint64_t owner, uint64_t next, const struct lrec *r,
                 unsigned n) {
    if (lbytes(r, n) > C2FS_BS) return -1;
    uint8_t *tmp = w->scratch[1];
    mzero(tmp, C2FS_BS);
    st32(tmp, DIRN_MAGIC);
    st64(tmp + 8, blk);
    st64(tmp + 16, owner);
    st16(tmp + 26, (uint16_t)n);
    st64(tmp + 32, next);
    size_t at = C2FS_BS;
    for (unsigned i = 0; i < n; i++) {
        at -= r[i].len;
        mcopy(tmp + at, r[i].p, r[i].len);
        st16(tmp + 40 + 2 * i, (uint16_t)at);
    }
    st16(tmp + 28, (uint16_t)at);
    st32(tmp + 4, c2j_crc(w, blk, tmp, C2FS_BS, 4));
    mcopy(out, tmp, C2FS_BS);
    return 0;
}

/* Write an image (in a scratch buffer) to blk through the transaction. */
static int nwrite(struct c2w *w, uint64_t blk, const uint8_t *img, int fill) {
    struct bbuf *b;
    if (bc_get(w->c, blk, fill, &b)) return bad(w);
    mcopy(b->data, img, C2FS_BS);
    return mput(w, b);
}

/* Change entry i of internal node blk: its key (child kept). */
static int iset_key(struct c2w *w, uint64_t blk, unsigned i, struct key k) {
    struct bbuf *b;
    if (mget(w, blk, &b)) return C2O_EIO;
    st64(b->data + 40 + 24 * i, k.hash);
    st32(b->data + 40 + 24 * i + 8, k.seq);
    st32(b->data + 4, c2j_crc(w, blk, b->data, C2FS_BS, 4));
    return mput(w, b);
}

/* The node at level lv got a new first key: the separators above follow. */
static int fix_up(struct c2w *w, const struct dpath *p, unsigned lv, struct key k) {
    for (unsigned l = lv; l-- > 0;) {
        int r = iset_key(w, p->blk[l], p->idx[l], k);
        if (r) return r;
        if (p->idx[l]) break;
    }
    return 0;
}

static void ihdr(struct c2w *w, uint8_t *img, uint64_t blk, uint64_t owner, unsigned depth, unsigned cnt) {
    (void)w;
    mzero(img, 40);
    st32(img, DIRN_MAGIC);
    st64(img + 8, blk);
    st64(img + 16, owner);
    st16(img + 24, (uint16_t)depth);
    st16(img + 26, (uint16_t)cnt);
}

/* Insert (k, child) after entry p->idx[lv] of the internal node at level
 * lv (lv < 0: the root split: a new root over left and child). */
static int iinsert(struct c2w *w, struct c2ino *d, const struct dpath *p, int lv, struct key k, uint64_t child,
                   struct key leftkey) {
    unsigned D = p->depth;
    if (lv < 0) {
        if (D + 1 > MAX_DEPTH) return bad(w);
        uint64_t nb;
        int r = alloc1(w, p->blk[0], &nb);
        if (r) return r == C2O_ENOSPC ? bad(w) : r;
        uint8_t *img = w->scratch[0];
        mzero(img, C2FS_BS);
        ihdr(w, img, nb, d->in.ino, D + 1, 2);
        uint64_t kids[2] = { p->blk[0], child };
        struct key ks[2] = { leftkey, k };
        for (int i = 0; i < 2; i++) {
            st64(img + 40 + 24 * i, ks[i].hash);
            st32(img + 40 + 24 * i + 8, ks[i].seq);
            st64(img + 40 + 24 * i + 16, kids[i]);
        }
        st32(img + 4, c2j_crc(w, nb, img, C2FS_BS, 4));
        if ((r = nwrite(w, nb, img, 0))) return r;
        dset(d, nb, D + 1, dentries(d));
        d->in.blocks++;
        return 0;
    }
    uint64_t blk = p->blk[lv];
    unsigned at = p->idx[lv] + 1, depth = D - (unsigned)lv;
    uint8_t *ent = w->ient;                               /* the recursion below starts after its last use */
    struct bbuf *b;
    if (mget(w, blk, &b)) return C2O_EIO;
    unsigned cnt = le16(b->data + 26);
    mcopy(ent, b->data + 40, 24 * cnt);
    bc_put(w->c, b);
    for (unsigned i = cnt; i > at; i--) mcopy(ent + 24 * i, ent + 24 * (i - 1), 24);
    mzero(ent + 24 * at, 24);
    st64(ent + 24 * at, k.hash);
    st32(ent + 24 * at + 8, k.seq);
    st64(ent + 24 * at + 16, child);
    cnt++;
    unsigned left = cnt <= DIR_INTERNAL_MAX ? cnt : cnt / 2, right = cnt - left;
    uint8_t *img = w->scratch[0];
    int r = 0;
    uint64_t nb = 0;
    struct key rk = { 0, 0 }, lk = ikey(ent);
    if (right) {
        /* Split: the first half stays, the rest moves to a new node. */
        if ((r = alloc1(w, blk, &nb))) return r == C2O_ENOSPC ? bad(w) : r;
        d->in.blocks++;
        mzero(img, C2FS_BS);
        ihdr(w, img, nb, d->in.ino, depth, right);
        mcopy(img + 40, ent + 24 * left, 24 * right);
        rk = ikey(img + 40);
        st32(img + 4, c2j_crc(w, nb, img, C2FS_BS, 4));
        r = nwrite(w, nb, img, 0);
    }
    if (!r) {
        mzero(img, C2FS_BS);
        ihdr(w, img, blk, d->in.ino, depth, left);
        mcopy(img + 40, ent, 24 * left);
        st32(img + 4, c2j_crc(w, blk, img, C2FS_BS, 4));
        r = nwrite(w, blk, img, 1);
    }
    if (r || !right) return r;
    return iinsert(w, d, p, lv - 1, rk, nb, lk);
}

/* Add a record (key k) to directory d. */
static int dadd(struct c2w *w, struct c2ino *d, struct key k, uint16_t type, uint64_t ino, const char *name,
                size_t len) {
    uint8_t rec[24 + C2FS_NAME_MAX];
    st64(rec, k.hash);
    st32(rec + 8, k.seq);
    st16(rec + 12, type);
    st16(rec + 14, (uint16_t)len);
    st64(rec + 16, ino);
    mcopy(rec + 24, name, len);
    struct lrec nr = { rec, (uint16_t)(24 + len) };
    int r;
    if (!droot(d)) {
        uint64_t nb;
        if ((r = alloc1(w, d->in.ino ? data_start(w, ino_group(w, d->in.ino)) : 0, &nb)))
            return r == C2O_ENOSPC ? bad(w) : r;
        uint8_t *img = w->scratch[0];
        lpack(w, img, nb, d->in.ino, 0, &nr, 1);
        if ((r = nwrite(w, nb, img, 0))) return r;
        dset(d, nb, 0, 1);
        d->in.blocks = 1;
        return 0;
    }
    struct dpath p;
    if ((r = dfind(w, d, k, &p))) return r;
    unsigned D = p.depth;
    uint64_t leaf = p.blk[D];
    uint8_t *img = w->limg;
    struct lrec *recs = w->lrecs;
    struct bbuf *b;
    if ((r = mget(w, leaf, &b))) goto out;
    mcopy(img, b->data, C2FS_BS);
    bc_put(w->c, b);
    unsigned n = ldecode(img, recs), pos = 0;
    while (pos < n && key_lt(ikey(recs[pos].p), k)) pos++;
    for (unsigned i = n; i > pos; i--) recs[i] = recs[i - 1];
    recs[pos] = nr;
    n++;
    uint64_t next = le64(img + 32);
    uint8_t *out = w->scratch[0];
    if (!lpack(w, out, leaf, d->in.ino, next, recs, n)) {
        if ((r = nwrite(w, leaf, out, 1))) goto out;
        if (pos == 0) r = fix_up(w, &p, D, k);
        goto out;
    }
    /* Split by bytes: the left keeps about half. */
    size_t total = 0, half, acc = 0;
    for (unsigned i = 0; i < n; i++) total += recs[i].len + 2u;
    half = total / 2;
    unsigned m = 0;
    while (m < n - 1 && acc + recs[m].len + 2u <= half) acc += recs[m++].len + 2u;
    if (m == 0) m = 1;
    uint64_t nb;
    if ((r = alloc1(w, leaf, &nb))) {
        if (r == C2O_ENOSPC) r = bad(w);
        goto out;
    }
    d->in.blocks++;
    if (lpack(w, out, nb, d->in.ino, next, recs + m, n - m)) {
        r = bad(w);
        goto out;
    }
    struct key rk = ikey(recs[m].p), lk = ikey(recs[0].p);
    if ((r = nwrite(w, nb, out, 0))) goto out;
    if (lpack(w, out, leaf, d->in.ino, nb, recs, m)) {
        r = bad(w);
        goto out;
    }
    if ((r = nwrite(w, leaf, out, 1))) goto out;
    if (pos == 0 && (r = fix_up(w, &p, D, k))) goto out;
    r = iinsert(w, d, &p, (int)D - 1, rk, nb, lk);
out:
    if (!r) dset(d, droot(d), ddepth(d), dentries(d) + 1);
    return r;
}

/* The leaf before the one at the end of p, or 0. */
static int dprev(struct c2w *w, struct c2ino *d, const struct dpath *p, uint64_t *prev) {
    *prev = 0;
    unsigned D = p->depth;
    for (unsigned l = D; l-- > 0;) {
        if (!p->idx[l]) continue;
        struct held h;
        if (c2fs_i_node_get(&w->fs, p->blk[l], DIRN_MAGIC, d->in.ino, D - l, &h)) return bad(w);
        uint64_t blk = le64(h.d + 40 + 24 * (p->idx[l] - 1) + 16);
        c2fs_i_put(&w->fs, &h);
        for (unsigned ll = l + 1; ll < D; ll++) {
            if (c2fs_i_node_get(&w->fs, blk, DIRN_MAGIC, d->in.ino, D - ll, &h)) return bad(w);
            blk = le64(h.d + 40 + 24 * (le16(h.d + 26) - 1u) + 16);
            c2fs_i_put(&w->fs, &h);
        }
        *prev = blk;
        return 0;
    }
    return 0;
}

/* Take entry p->idx[lv] out of the internal node at level lv (its child is gone). */
static int iremove(struct c2w *w, struct c2ino *d, const struct dpath *p, int lv) {
    if (lv < 0) {
        dset(d, 0, 0, dentries(d));
        return 0;
    }
    uint64_t blk = p->blk[lv];
    unsigned at = p->idx[lv];
    uint8_t *img = w->scratch[0];
    struct bbuf *b;
    if (mget(w, blk, &b)) return C2O_EIO;
    mcopy(img, b->data, C2FS_BS);
    bc_put(w->c, b);
    unsigned cnt = le16(img + 26);
    if (cnt == 1) {
        int r = free_run(w, blk, 1);
        if (r) return r;
        d->in.blocks--;
        return iremove(w, d, p, lv - 1);
    }
    for (unsigned i = at; i + 1 < cnt; i++) mcopy(img + 40 + 24 * i, img + 40 + 24 * (i + 1), 24);
    cnt--;
    mzero(img + 40 + 24 * cnt, 24);
    st16(img + 26, (uint16_t)cnt);
    st32(img + 4, 0);
    st32(img + 4, c2j_crc(w, blk, img, C2FS_BS, 4));
    struct key first = ikey(img + 40);
    int r = nwrite(w, blk, img, 1);
    if (r) return r;
    return at == 0 ? fix_up(w, p, (unsigned)lv, first) : 0;
}

/* Remove the record with key k from d. */
static int ddel(struct c2w *w, struct c2ino *d, struct key k) {
    struct dpath p;
    int r = dfind(w, d, k, &p);
    if (r) return r;
    unsigned D = p.depth;
    uint64_t leaf = p.blk[D];
    uint8_t *img = w->limg;
    struct lrec *recs = w->lrecs;
    struct bbuf *b;
    if ((r = mget(w, leaf, &b))) goto out;
    mcopy(img, b->data, C2FS_BS);
    bc_put(w->c, b);
    unsigned n = ldecode(img, recs), pos = 0;
    while (pos < n && key_lt(ikey(recs[pos].p), k)) pos++;
    if (pos == n || key_lt(k, ikey(recs[pos].p))) {
        r = bad(w);
        goto out;
    }
    for (unsigned i = pos; i + 1 < n; i++) recs[i] = recs[i + 1];
    n--;
    uint64_t next = le64(img + 32);
    if (n) {
        uint8_t *out = w->scratch[0];
        lpack(w, out, leaf, d->in.ino, next, recs, n);
        struct key first = ikey(recs[0].p);
        if ((r = nwrite(w, leaf, out, 1))) goto out;
        if (pos == 0) r = fix_up(w, &p, D, first);
        goto out;
    }
    /* The leaf is empty: out of the chain and the tree. */
    uint64_t prev;
    if ((r = dprev(w, d, &p, &prev))) goto out;
    if (prev) {
        if ((r = mget(w, prev, &b))) goto out;
        st64(b->data + 32, next);
        st32(b->data + 4, c2j_crc(w, prev, b->data, C2FS_BS, 4));
        if ((r = mput(w, b))) goto out;
    }
    if ((r = free_run(w, leaf, 1))) goto out;
    d->in.blocks--;
    r = iremove(w, d, &p, (int)D - 1);
out:
    if (!r) dset(d, droot(d), droot(d) ? ddepth(d) : 0, dentries(d) - 1);
    return r;
}

/* Look name up in d, for a change: 1 (found: *ino, *type, *k its key), 0
 * (not there: *k the key a new entry takes), or an error. */
static int dscan(struct c2w *w, struct c2ino *d, const char *name, size_t len, uint64_t *ino, uint16_t *type,
                 struct key *k) {
    uint64_t h;
    int r = c2fs_i_name_key(&w->fs, &d->in, name, len, &h);
    if (r) return r == C2O_ENOENT ? C2O_ENAMETOOLONG : r;
    int fold = !!(d->in.flags & C2FS_F_FOLD);
    char qk[FOLD_OUT_MAX(C2FS_NAME_MAX)], ck[FOLD_OUT_MAX(C2FS_NAME_MAX)];
    int ql = (int)len;
    if (fold) {
        ql = fold_name(name, len, qk, sizeof qk);
        if (ql < 0) return ql;
    }
    k->hash = h;
    k->seq = 0;
    if (!droot(d)) return 0;
    /* Seqs in use for h (a few at most: same 64-bit hash). */
    uint32_t used[64], nused = 0;
    struct dpath p;
    if ((r = dfind(w, d, (struct key){ h, 0 }, &p))) return r;
    uint64_t leaf = p.blk[p.depth];
    int found = 0;
    for (uint64_t guard = 0; leaf && guard <= w->fs.sb.blocks; guard++) {
        struct held hd;
        if (c2fs_i_leaf_get(&w->fs, leaf, d->in.ino, &hd)) return bad(w);
        unsigned n = le16(hd.d + 26);
        int past = 0;
        for (unsigned i = 0; i < n && !past; i++) {
            const uint8_t *rec = hd.d + le16(hd.d + 40 + 2 * i);
            uint64_t rh = le64(rec);
            if (rh < h) continue;
            if (rh > h) {
                past = 1;
                break;
            }
            uint16_t nl = le16(rec + 14);
            const char *nm = (const char *)rec + 24;
            int same;
            if (fold) {
                int cl = fold_name(nm, nl, ck, sizeof ck);
                same = cl == ql && !__builtin_memcmp(ck, qk, (size_t)ql);
            } else {
                same = nl == len && !__builtin_memcmp(nm, name, len);
            }
            if (same) {
                *ino = le64(rec + 16);
                *type = le16(rec + 12);
                k->seq = le32(rec + 8);
                found = 1;
                past = 1;
                break;
            }
            if (nused < 64) used[nused++] = le32(rec + 8);
        }
        uint64_t next = le64(hd.d + 32);
        c2fs_i_put(&w->fs, &hd);
        if (past || found) break;
        leaf = next;
    }
    if (found) return 1;
    /* The smallest seq not in use. */
    for (uint32_t s = 0;; s++) {
        int in = 0;
        for (uint32_t i = 0; i < nused && !in; i++) in = used[i] == s;
        if (!in) {
            k->seq = s;
            break;
        }
        if (s == 0xffffffffu) return C2O_ENOSPC;
    }
    return 0;
}

static int dchanged(struct c2w *w, struct c2ino *d) {
    d->in.mtime = d->in.ctime = now(w);
    return inode_store(w, d);
}

/* ---- operations ---- */

static int op_create(struct c2w *w, struct c2ino *dir, const char *name, size_t len, const struct c2w_new *nw,
                     struct c2ino **out) {
    if (w->ro) return C2O_EROFS;
    if (dir->in.type != C2O_T_DIR) return C2O_ENOTDIR;
    if (!dir->in.nlink) return C2O_ENOENT;
    if (nw->type != C2O_T_FILE && nw->type != C2O_T_DIR && nw->type != C2O_T_LINK) return C2O_EINVAL;
    if (nw->type == C2O_T_LINK && (!nw->target_len || nw->target_len > 4095)) return C2O_EINVAL;
    uint64_t ino;
    uint16_t type;
    struct key k;
    int r = dscan(w, dir, name, len, &ino, &type, &k);
    if (r < 0) return r;
    if (r == 1) return C2O_EEXIST;
    if (!w->free_i) return C2O_ENOSPC;
    if ((r = reserve(w, MAX_DEPTH + 3))) return r;
    if ((r = c2j_begin(w, CR_DIR + 2 * CR_INODE + 4))) return r;
    if ((r = ialloc(w, ino_group(w, dir->in.ino), nw->type == C2O_T_DIR, &ino))) return r == C2O_ENOSPC ? bad(w) : r;
    struct c2fs_inode in;
    mzero(&in, sizeof in);
    in.ino = ino;
    in.gen = ++w->gen;
    in.type = nw->type;
    in.mode = nw->mode & 07777;
    in.uid = nw->uid;
    in.gid = nw->gid;
    in.nlink = 1;
    in.atime = in.mtime = in.ctime = in.btime = now(w);
    if (nw->type == C2O_T_DIR) {
        in.flags = dir->in.flags & C2FS_F_FOLD;
        st64(in.area + 24, dir->in.ino);
    } else {
        st16(in.area, EX_MAGIC);
        st16(in.area + 6, ROOT_EXT_MAX);
    }
    struct c2ino *ip = icache_new(w, &in);
    if (!ip) return bad(w);
    ip->ext_loaded = 1;
    if (nw->type == C2O_T_LINK) {
        ip->in.size = nw->target_len;
        if (nw->target_len <= C2FS_INLINE_MAX) {
            ip->in.flags = C2FS_F_INLINE;
            mzero(ip->in.area, 152);
            mcopy(ip->in.area, nw->target, nw->target_len);
        } else {
            uint64_t b;
            if ((r = alloc1(w, data_start(w, ino_group(w, ino)), &b))) goto fail;
            struct bbuf *bb;
            if (bc_get(w->c, b, 0, &bb)) {
                r = bad(w);
                goto fail;
            }
            mzero(bb->data, C2FS_BS);
            mcopy(bb->data, nw->target, nw->target_len);
            bc_dirty(w->c, bb);                               /* data: ordered, not journaled */
            bc_put(w->c, bb);
            if ((r = ext_insert(w, ip, 0, b, 1)) || (r = ext_store(w, ip))) goto fail;
        }
    }
    if ((r = inode_store(w, ip))) goto fail;
    if ((r = dadd(w, dir, k, nw->type, ino, name, len))) goto fail;
    if ((r = dchanged(w, dir))) goto fail;
    *out = ip;
    return 0;
fail:
    if (r == C2O_ENOSPC) r = bad(w);
    c2j_fail(w);
    ip->in.nlink = 1;                                         /* not freed: the volume is read-only now */
    c2w_iput(w, ip);
    return r;
}

static int op_link(struct c2w *w, struct c2ino *dir, const char *name, size_t len, struct c2ino *ip) {
    if (w->ro) return C2O_EROFS;
    if (dir->in.type != C2O_T_DIR) return C2O_ENOTDIR;
    if (!dir->in.nlink) return C2O_ENOENT;
    if (ip->in.type == C2O_T_DIR) return C2O_EISDIR;
    if (!ip->in.nlink) return C2O_ENOENT;
    if (ip->in.nlink >= 0xffff) return C2O_ENOSPC;
    uint64_t ino;
    uint16_t type;
    struct key k;
    int r = dscan(w, dir, name, len, &ino, &type, &k);
    if (r < 0) return r;
    if (r == 1) return C2O_EEXIST;
    if ((r = reserve(w, MAX_DEPTH + 2))) return r;
    if ((r = c2j_begin(w, CR_DIR + 2 * CR_INODE))) return r;
    if ((r = dadd(w, dir, k, ip->in.type, ip->in.ino, name, len))) return r;
    ip->in.nlink++;
    ip->in.ctime = now(w);
    if ((r = inode_store(w, ip))) return r;
    return dchanged(w, dir);
}

/* The name's inode lost a name (in this handle): on the orphan list if it has none left. */
static int unname(struct c2w *w, struct c2ino *ip) {
    ip->in.nlink--;
    ip->in.ctime = now(w);
    if (!ip->in.nlink) return orphan_add(w, ip);
    return inode_store(w, ip);
}

static int is_empty_dir(struct c2ino *ip) { return ip->in.type != C2O_T_DIR || !dentries(ip); }

static int op_remove(struct c2w *w, struct c2ino *dir, const char *name, size_t len) {
    if (w->ro) return C2O_EROFS;
    if (dir->in.type != C2O_T_DIR) return C2O_ENOTDIR;
    uint64_t ino;
    uint16_t type;
    struct key k;
    int r = dscan(w, dir, name, len, &ino, &type, &k);
    if (r == C2O_ENAMETOOLONG) return C2O_ENOENT;
    if (r < 0) return r;
    if (r == 0) return C2O_ENOENT;
    struct c2ino *ip;
    if ((r = c2w_iget(w, ino, &ip))) return r == C2O_ENOENT ? bad(w) : r;
    if (ip->in.type != type) r = bad(w);
    else if (!is_empty_dir(ip)) r = C2O_ENOTEMPTY;
    else if (!(r = c2j_begin(w, CR_DIR + 3 * CR_INODE + 2)) && !(r = ddel(w, dir, k)) && !(r = unname(w, ip)))
        r = dchanged(w, dir);
    c2w_iput(w, ip);
    return r;
}

static int op_rename(struct c2w *w, struct c2ino *od, const char *oname, size_t olen, struct c2ino *nd,
                     const char *nname, size_t nlen, unsigned flags) {
    if (w->ro) return C2O_EROFS;
    if (od->in.type != C2O_T_DIR || nd->in.type != C2O_T_DIR) return C2O_ENOTDIR;
    if (!nd->in.nlink) return C2O_ENOENT;
    uint64_t sino, tino = 0;
    uint16_t stype, ttype;
    struct key sk, tk;
    int r = dscan(w, od, oname, olen, &sino, &stype, &sk);
    if (r == C2O_ENAMETOOLONG) return C2O_ENOENT;
    if (r < 0) return r;
    if (r == 0) return C2O_ENOENT;
    r = dscan(w, nd, nname, nlen, &tino, &ttype, &tk);
    if (r < 0) return r;
    int has_t = r == 1;
    struct c2ino *s = 0, *t = 0;
    if ((r = c2w_iget(w, sino, &s))) return r == C2O_ENOENT ? bad(w) : r;
    if (has_t && (r = c2w_iget(w, tino, &t))) {
        c2w_iput(w, s);
        return r == C2O_ENOENT ? bad(w) : r;
    }
    if (has_t && od == nd && tk.hash == sk.hash && tk.seq == sk.seq) {
        /* The same entry: a new spelling of the name (or the same one). */
        if (olen == nlen && !__builtin_memcmp(oname, nname, olen)) goto done;
        if ((r = reserve(w, MAX_DEPTH + 2)) || (r = c2j_begin(w, 2 * CR_DIR + 2 * CR_INODE))) goto done;
        if ((r = ddel(w, od, sk))) goto done;
        struct key k2;
        uint64_t x;
        uint16_t xt;
        if ((r = dscan(w, nd, nname, nlen, &x, &xt, &k2)) != 0) {
            r = r == 1 ? bad(w) : r;
            goto done;
        }
        if ((r = dadd(w, nd, k2, stype, sino, nname, nlen))) goto done;
        s->in.ctime = now(w);
        if (!(r = inode_store(w, s))) r = dchanged(w, od);
        goto done;
    }
    if (has_t && t == s) goto done;                           /* two names of one file: nothing to do */
    if (has_t && (flags & C2O_RENAME_NOREPLACE)) {
        r = C2O_EEXIST;
        goto done;
    }
    if (s->in.type == C2O_T_DIR) {                            /* not into itself or below it */
        uint64_t at = nd->in.ino;
        for (uint64_t steps = 0; steps <= w->fs.sb.inodes; steps++) {
            if (at == sino) {
                r = C2O_EINVAL;
                goto done;
            }
            if (at == C2FS_ROOT) break;
            struct c2ino *a;
            if ((r = c2w_iget(w, at, &a))) {
                if (r != C2O_ENOMEM) r = bad(w);
                goto done;
            }
            uint64_t up = dparent(a);
            c2w_iput(w, a);
            if (up == at) break;
            at = up;
        }
    }
    if (t) {
        if (s->in.type == C2O_T_DIR && t->in.type != C2O_T_DIR) r = C2O_ENOTDIR;
        else if (s->in.type != C2O_T_DIR && t->in.type == C2O_T_DIR) r = C2O_EISDIR;
        else if (!is_empty_dir(t)) r = C2O_ENOTEMPTY;
        if (r) goto done;
    }
    if ((r = reserve(w, MAX_DEPTH + 2)) || (r = c2j_begin(w, 2 * CR_DIR + 4 * CR_INODE + 2))) goto done;
    if (t) {
        if ((r = ddel(w, nd, tk)) || (r = unname(w, t))) goto done;
    }
    if ((r = ddel(w, od, sk))) goto done;
    /* The new name's key, now the old entry (and the target) are gone. */
    struct key k2;
    uint64_t x;
    uint16_t xt;
    if ((r = dscan(w, nd, nname, nlen, &x, &xt, &k2)) != 0) {
        r = r == 1 ? bad(w) : r;
        goto done;
    }
    if ((r = dadd(w, nd, k2, stype, sino, nname, nlen))) goto done;
    s->in.ctime = now(w);
    if (s->in.type == C2O_T_DIR) st64(s->in.area + 24, nd->in.ino);
    if ((r = inode_store(w, s))) goto done;
    if ((r = dchanged(w, od))) goto done;
    if (nd != od) r = dchanged(w, nd);
done:
    if (t) c2w_iput(w, t);
    c2w_iput(w, s);
    return r;
}

/* Zero the old last block past size: data written there before a crash
 * (it can reach the disk before the size that covers it) must not show
 * when the file grows. Ext ready (ext_load). */
static int zero_tail(struct c2w *w, struct c2ino *ip, uint64_t size) {
    if (!(size % C2FS_BS)) return 0;
    uint32_t i = ext_at(ip, size / C2FS_BS);
    if (i >= ip->next || ip->ext[i].lblk > size / C2FS_BS) return 0;   /* a hole */
    struct bbuf *b;
    if (bc_get(w->c, ip->ext[i].pblk + (size / C2FS_BS - ip->ext[i].lblk), 1, &b)) return bad(w);
    mzero(b->data + size % C2FS_BS, C2FS_BS - size % C2FS_BS);
    bc_dirty(w->c, b);
    bc_put(w->c, b);
    return 0;
}

long c2w_write(struct c2w *w, struct c2ino *ip, uint64_t off, size_t n, c2w_copyin_fn copy, void *cctx) {
    if (w->ro) return C2O_EROFS;
    if (ip->in.type != C2O_T_FILE) return C2O_EINVAL;
    if (off >= FILE_MAX) return n ? C2O_ENOSPC : 0;
    if (n > FILE_MAX - off) n = (size_t)(FILE_MAX - off);
    if (!n) return 0;
    int r = ext_load(w, ip);
    if (r) return r;
    if (off + n > ip->in.size && (r = zero_tail(w, ip, ip->in.size))) return r;
    size_t done = 0;
    while (done < n) {
        uint64_t at = off + done, lb = at / C2FS_BS, last = (off + n - 1) / C2FS_BS;
        uint64_t nblk = last - lb + 1 < CHUNK ? last - lb + 1 : CHUNK;
        /* Room: the chunk's blocks and the tree's growth. */
        uint64_t need = nblk + MAX_DEPTH + RUNS / 2 + 2;
        if (reserve(w, need)) {
            if (avail(w) <= MAX_DEPTH + RUNS / 2 + 3) {
                r = C2O_ENOSPC;
                break;
            }
            nblk = avail(w) - (MAX_DEPTH + RUNS / 2 + 3);
            if (nblk > CHUNK) nblk = CHUNK;
        }
        uint32_t tree_now = ip->ntree;
        uint32_t credits = 2 * RUNS + tree_now + ext_tree_need(ip->next + RUNS) + 2 * MAX_DEPTH + CR_INODE + 2;
        if (credits > w->max_tx) {
            r = C2O_ENOSPC;                                   /* a map too big to rewrite in one transaction */
            break;
        }
        if ((r = c2j_begin(w, credits))) break;
        int runs = 0, changed = 0;
        size_t chunk_done = 0;
        uint64_t run_lo = 0, run_hi = 0;                  /* the last run allocated: fresh blocks */
        for (uint64_t k = 0; k < nblk; k++) {
            uint64_t l = lb + k;
            uint32_t i = ext_at(ip, l);
            uint64_t pb = 0;
            if (i < ip->next && ip->ext[i].lblk <= l) {
                pb = ip->ext[i].pblk + (l - ip->ext[i].lblk);
            } else {
                if (runs == RUNS) break;
                /* A run for this hole and the rest of the chunk's hole. */
                uint64_t hole_end = i < ip->next ? ip->ext[i].lblk : ~0ull;
                uint64_t want = lb + nblk - l;
                if (hole_end - l < want) want = hole_end - l;
                uint64_t goal = i > 0 ? ip->ext[i - 1].pblk + (l - ip->ext[i - 1].lblk)
                                      : data_start(w, ino_group(w, ip->in.ino));
                uint32_t got;
                if ((r = alloc_run(w, goal, (uint32_t)want, &pb, &got))) {
                    if (r == C2O_ENOSPC) r = bad(w);
                    break;
                }
                if ((r = ext_insert(w, ip, l, pb, got))) {
                    int r3 = free_run(w, pb, got);        /* not mapped: give it back */
                    if (r3) r = r3;
                    break;
                }
                runs++;
                changed = 1;
                run_lo = pb, run_hi = pb + got;
            }
            int fresh = pb >= run_lo && pb < run_hi;
            uint64_t bstart = l * C2FS_BS;
            size_t inb = (size_t)((off + done + chunk_done) - bstart);
            size_t cnt = C2FS_BS - inb;
            if (cnt > n - done - chunk_done) cnt = n - done - chunk_done;
            /* A block past the old size: no need to read it if we fill or zero it all. */
            int whole = inb == 0 && cnt == C2FS_BS;
            int past = bstart >= ip->in.size;
            struct bbuf *b;
            if (bc_get(w->c, pb, !(whole || fresh || past), &b)) {
                r = bad(w);
                break;
            }
            if (!whole && (fresh || past)) mzero(b->data, C2FS_BS);   /* what isn't written reads as zero */
            int e = copy(cctx, done + chunk_done, b->data + inb, cnt);
            if (e && bstart + inb >= ip->in.size) mzero(b->data + inb, cnt);   /* no half copy past the end */
            bc_dirty(w->c, b);
            bc_put(w->c, b);
            if (e) {
                r = e;
                break;
            }
            chunk_done += cnt;
        }
        if (changed) {
            int r2 = ext_store(w, ip);
            if (r2) {
                c2j_fail(w);                              /* a half-written map is never committed */
                r = r2;
                done += chunk_done;
                break;
            }
        }
        done += chunk_done;
        if (chunk_done || changed) {
            if (off + done > ip->in.size) ip->in.size = off + done;
            ip->in.mtime = ip->in.ctime = now(w);
            int r2 = inode_store(w, ip);
            if (r2) {
                c2j_fail(w);
                r = r2;
                break;
            }
        }
        if (r) break;
    }
    return done ? (long)done : (r ? r : 0);
}

static int op_truncate(struct c2w *w, struct c2ino *ip, uint64_t size) {
    if (w->ro) return C2O_EROFS;
    if (ip->in.type != C2O_T_FILE) return C2O_EINVAL;
    if (size > FILE_MAX) return C2O_ENOSPC;
    int r = ext_load(w, ip);
    if (r) return r;
    uint64_t old = ip->in.size;
    /* The rest of the (new or old) last block reads as zero. */
    if (size != old && (r = zero_tail(w, ip, size < old ? size : old))) return r;
    if (size > old && ip->next) {
        /* Growing: blocks still mapped past the old size (a write that
         * stopped early, a shrink a crash cut short) hold old bytes the new
         * size would show. Drop them first; the hole reads as zeros. */
        const struct c2ext *e = &ip->ext[ip->next - 1];
        if (e->lblk + e->len > (old + C2FS_BS - 1) / C2FS_BS && (r = shrink(w, ip, 0))) return r;
    }
    /* A smaller size goes on the orphan list in the same transaction
     * (format section 7): a crash before shrink finishes leaves no blocks
     * past the size for long, and the next mount drops them. */
    if ((r = c2j_begin(w, 2 * CR_INODE + 2))) return r;
    ip->in.size = size;
    if (size != old) ip->in.mtime = ip->in.ctime = now(w);
    if ((r = size < old ? orphan_add(w, ip) : inode_store(w, ip))) return r;
    if (size < old) return shrink(w, ip, 0);
    return 0;
}

static int op_setattr(struct c2w *w, struct c2ino *ip, const struct c2w_attr *a) {
    if (w->ro) return C2O_EROFS;
    int r = c2j_begin(w, CR_INODE);
    if (r) return r;
    int64_t t = now(w);
    struct c2fs_inode *n = &ip->in;
    if (a->mask & C2O_SET_MODE) n->mode = a->mode & 07777;
    if (a->mask & C2O_SET_UID) n->uid = a->uid;
    if (a->mask & C2O_SET_GID) n->gid = a->gid;
    if (a->mask & C2O_SET_FLAGS) n->flags = (n->flags & ~(uint32_t)C2O_ATTR_MASK) | (a->flags & C2O_ATTR_MASK);
    if (a->mask & C2O_SET_ATIME) n->atime = a->atime;
    if (a->mask & C2O_SET_ATIME_NOW) n->atime = t;
    if (a->mask & C2O_SET_MTIME) n->mtime = a->mtime;
    if (a->mask & C2O_SET_MTIME_NOW) n->mtime = t;
    if (a->mask & C2O_SET_BTIME) n->btime = a->btime;
    if (a->mask) n->ctime = t;
    return inode_store(w, ip);
}

int c2w_sync(struct c2w *w) {
    if (w->ro) return C2O_EIO;
    if (w->ntx) return c2j_commit(w);
    return bc_sync(w->c) ? bad(w) : 0;
}

int c2w_commit(struct c2w *w) {
    if (w->ro) return 0;
    return c2j_commit(w);
}

int c2w_checkpoint(struct c2w *w) {
    if (w->ro) return C2O_EIO;
    return c2j_checkpoint(w);
}

/* ---- mount ---- */

static int io_get(void *ctx, uint64_t blk, const uint8_t **data, void **hold, uint32_t **mark) {
    struct c2w *w = ctx;
    struct bbuf *b;
    int r = bc_get(w->c, blk, 1, &b);
    if (r) return r;
    *data = b->data;
    *hold = b;
    *mark = &b->mark;
    return 0;
}
static void io_put(void *ctx, void *hold) { bc_put(((struct c2w *)ctx)->c, hold); }

static uint32_t log_blocks(uint32_t n) { return n + (n + JD_TAGS - 1) / JD_TAGS + 1; }

static void wfree(struct c2w *w) {
    for (unsigned i = 0; i < IHASH; i++)
        while (w->ihash[i]) icache_drop(w, w->ihash[i]);
    if (w->busy) {
        c2j_busy_clear(w);
        zfree(w, w->busy);
    }
    zfree(w, w->gfree_b);
    zfree(w, w->gfree_i);
    zfree(w, w->gdirs);
    zfree(w, w->tx);
    zfree(w, w->txh);
    zfree(w, w->lrecs);
    zfree(w, w);
}

/* Finish the orphan list (format section 7). */
static int orphans(struct c2w *w) {
    uint64_t o = w->fs.sb.orphan;
    for (uint64_t steps = 0; o && steps < w->fs.sb.inodes; steps++) {
        struct c2fs_inode in;
        int r = c2fs_iget(&w->fs, o, &in);
        if (r == C2O_ENOENT) {
            /* A free inode: the list ends (an old list). */
            if ((r = c2j_begin(w, 1))) return r;
            w->fs.sb.orphan = 0;
            return c2j_sb_dirty(w);
        }
        if (r) return r;
        struct c2ino *ip = icache_new(w, &in);
        if (!ip) return C2O_ENOMEM;
        ip->on_orphan = 1;
        uint64_t next = in.orphan;
        if (in.nlink) {
            if ((r = shrink(w, ip, 0))) return r;
            if (ip->on_orphan) {                         /* nothing past the size: just off the list */
                if ((r = c2j_begin(w, 2 * CR_INODE)) || (r = orphan_del(w, ip))) return r;
            }
            ip->refs = 0;
            icache_drop(w, ip);
        } else {
            c2w_iput(w, ip);                             /* frees it */
            if (w->ro) return C2O_EIO;
        }
        w->st.orphans_done++;
        o = next;
        if (w->fs.sb.orphan != o) return C2O_EIO;        /* the head moved as we took each off */
    }
    return o ? C2O_EIO : 0;
}

int c2w_mount(struct c2w **out, struct bcache *c, uint64_t nblocks, struct c2w_env env, unsigned flags) {
    *out = 0;
    struct c2w *w = env.alloc(env.ctx, sizeof *w);
    if (!w) return C2O_ENOMEM;
    w->c = c;
    w->env = env;
    w->flags = flags;
    w->gen = (uint32_t)env.now(env.ctx);
    int r = c2fs_open(&w->fs, (struct c2fs_io){ w, io_get, io_put }, nblocks);
    int replay = r == C2O_EBUSY;
    if (r && !replay) {
        zfree(w, w);
        return r;
    }
    struct c2fs_sb *s = &w->fs.sb;
    {
        struct bbuf *b;
        if (bc_get(c, w->fs.used_backup ? s->blocks - 1 : 1, 1, &b)) {
            zfree(w, w);
            return C2O_EIO;
        }
        mcopy(w->sbimg, b->data, 512);
        bc_put(c, b);
    }
    /* The largest transaction: half the journal, a quarter of the cache. */
    uint32_t mt = c->nbuf / 4;
    if (mt > 4096) mt = 4096;
    while (mt && log_blocks(mt) > s->jlen / 2) mt--;
    if (mt < 2 * CR_DIR + 4 * CR_INODE + 4) {
        zfree(w, w);
        return C2O_EINVAL;
    }
    w->max_tx = mt;
    w->max_log = log_blocks(mt);
    for (w->txh_size = 1; w->txh_size < 2 * mt; w->txh_size *= 2) {}
    w->tx = zalloc(w, mt * sizeof *w->tx);
    w->txh = zalloc(w, w->txh_size * sizeof *w->txh);
    w->busy = zalloc(w, s->groups * sizeof *w->busy);
    w->gfree_b = zalloc(w, s->groups * sizeof(uint32_t));
    w->gfree_i = zalloc(w, s->groups * sizeof(uint32_t));
    w->gdirs = zalloc(w, s->groups * sizeof(uint32_t));
    w->lrecs = zalloc(w, LREC_MAX * sizeof(struct lrec));
    if (!w->tx || !w->txh || !w->busy || !w->gfree_b || !w->gfree_i || !w->gdirs || !w->lrecs) {
        wfree(w);
        return C2O_ENOMEM;
    }
    if (replay) {
        if (c2j_replay(w)) {
            wfree(w);
            return C2O_EIO;
        }
    } else {
        w->seq = s->jseq;
        w->head = 0;
    }
    w->free_b = w->free_i = 0;
    for (uint64_t g = 0; g < s->groups; g++) {
        if (c2fs_i_gd(&w->fs, g, &w->gfree_b[g], &w->gfree_i[g], &w->gdirs[g])) {
            wfree(w);
            return C2O_EIO;
        }
        w->free_b += w->gfree_b[g];
        w->free_i += w->gfree_i[g];
    }
    /* In use from here: RECOVER until a clean unmount. */
    s->incompat |= INCOMPAT_RECOVER;
    s->state &= ~1u;
    s->mounts++;
    s->mounted = now(w);
    s->jseq = w->seq;
    s->jtail = s->jhead = 0;
    if (c2j_sb_write(w, 1, 1)) {
        wfree(w);
        return C2O_EIO;
    }
    if (!(flags & C2W_NO_ORPHANS)) {
        if (orphans(w) || c2j_commit(w)) c2j_fail(w);     /* mounted, read-only */
    }
    *out = w;
    return 0;
}

/* ---- the operations: one that fails after changing anything fails the
 * volume (read-only, the running transaction never committed), so half an
 * operation never reaches the disk (D5 review) ---- */
static int settle(struct c2w *w, uint64_t c0, int r) {
    if (r < 0 && w->changes != c0 && !w->ro) c2j_fail(w);
    return r;
}
int c2w_create(struct c2w *w, struct c2ino *dir, const char *name, size_t len, const struct c2w_new *nw,
               struct c2ino **out) {
    uint64_t c0 = w->changes;
    return settle(w, c0, op_create(w, dir, name, len, nw, out));
}
int c2w_link(struct c2w *w, struct c2ino *dir, const char *name, size_t len, struct c2ino *ip) {
    uint64_t c0 = w->changes;
    return settle(w, c0, op_link(w, dir, name, len, ip));
}
int c2w_remove(struct c2w *w, struct c2ino *dir, const char *name, size_t len) {
    uint64_t c0 = w->changes;
    return settle(w, c0, op_remove(w, dir, name, len));
}
int c2w_rename(struct c2w *w, struct c2ino *od, const char *oname, size_t olen, struct c2ino *nd, const char *nname,
               size_t nlen, unsigned flags) {
    uint64_t c0 = w->changes;
    return settle(w, c0, op_rename(w, od, oname, olen, nd, nname, nlen, flags));
}
int c2w_truncate(struct c2w *w, struct c2ino *ip, uint64_t size) {
    uint64_t c0 = w->changes;
    return settle(w, c0, op_truncate(w, ip, size));
}
int c2w_setattr(struct c2w *w, struct c2ino *ip, const struct c2w_attr *a) {
    uint64_t c0 = w->changes;
    return settle(w, c0, op_setattr(w, ip, a));
}

static int mark_clean(struct c2w *w) {
    int r = c2j_checkpoint(w);
    if (r) return r;
    w->fs.sb.incompat &= ~INCOMPAT_RECOVER;
    w->fs.sb.state |= 1u;
    w->fs.sb.written = now(w);
    return c2j_sb_write(w, 1, 1);
}

int c2w_shutdown(struct c2w *w) {
    if (w->ro) return C2O_EIO;
    int r = mark_clean(w);
    w->ro = 1;
    w->shut = !r;                                        /* nothing more reaches the disk */
    return r;
}

void c2w_abandon(struct c2w *w) {
    w->ro = 1;
    (void)c2w_unmount(w);
}

int c2w_unmount(struct c2w *w) {
    int r = 0;
    for (unsigned i = 0; i < IHASH; i++)
        if (w->ihash[i]) r = C2O_EBUSY;
    if (!w->ro && !r) r = mark_clean(w);
    wfree(w);
    return r;
}
