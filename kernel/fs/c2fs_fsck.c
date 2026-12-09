/* c2fs's checker in C (disk lane D5, decision 027): every rule of the
 * format over a whole volume, as tools/c2fs.py's fsck checks them (the two
 * are written from the format page and each checks the other): the
 * superblocks, descriptors and bitmaps, every inode reachable from the
 * root or the orphan list, extent and directory trees (separators equal
 * to their child's first key, leaves chained in key order, never empty),
 * link counts, directory parents, and every block held by exactly one
 * thing and marked so. Pure; memory from the caller. Our own code. */
#define C2FS_WRITER
#include "c2fs_int.h"
#include "c2o_abi.h"
#include "gpt.h"                  /* crc32c */

struct ck {
    struct c2fs *fs;
    void *(*alloc)(size_t);
    void (*free)(void *);
    char *msgs;
    size_t cap, used;
    int problems;
    uint8_t *owned;               /* a bit per block */
    uint8_t *used_i, *reach;      /* a bit per inode (index = ino) */
    uint32_t *nlinks;             /* names found, per inode */
    uint8_t *nl_set;              /* nlinks counted for it */
    uint64_t *stack;              /* (ino, parent) pairs to walk */
    uint64_t nstack, stack_cap;
};

static void put_str(struct ck *k, const char *s) {
    while (*s && k->used + 1 < k->cap) k->msgs[k->used++] = *s++;
    if (k->cap) k->msgs[k->used < k->cap ? k->used : k->cap - 1] = 0;
}
static void put_num(struct ck *k, uint64_t v) {
    char b[21];
    int n = 0;
    do b[n++] = (char)('0' + v % 10); while ((v /= 10));
    char o[22];
    for (int i = 0; i < n; i++) o[i] = b[n - 1 - i];
    o[n] = 0;
    put_str(k, o);
}
/* One problem: "what a" (a omitted when ~0). */
static void problem(struct ck *k, const char *what, uint64_t a) {
    k->problems++;
    if (k->problems > 64) return;
    put_str(k, what);
    if (a != ~0ull) {
        put_str(k, " ");
        put_num(k, a);
    }
    put_str(k, "\n");
}

static int bit(const uint8_t *m, uint64_t i) { return m[i / 8] >> (i % 8) & 1; }
static void setbit(uint8_t *m, uint64_t i) { m[i / 8] |= (uint8_t)(1u << (i % 8)); }

static void own(struct ck *k, uint64_t b, const char *who) {
    if (b >= k->fs->sb.blocks) {
        problem(k, who, b);
        return;
    }
    if (bit(k->owned, b)) problem(k, "block held twice:", b);
    setbit(k->owned, b);
}

static int blk_get(struct ck *k, uint64_t b, struct held *h) { return c2fs_i_get(k->fs, b, h); }

/* ---- extents ---- */

struct ewalk {
    uint64_t last_end;            /* the next extent must start at or past it */
    uint64_t blocks;              /* data and tree blocks */
    int started, bad;
};

static void ext_list(struct ck *k, uint64_t ino, const uint8_t *ent, unsigned count, unsigned depth, struct ewalk *e) {
    for (unsigned i = 0; i < count && !e->bad; i++) {
        if (!depth) {
            const uint8_t *x = ent + 24 * i;
            uint64_t lb = le64(x), pb = le64(x + 8);
            uint32_t len = le32(x + 16);
            if (!len || len > (1u << 31) || lb + len < lb || (e->started && lb < e->last_end) ||
                !c2fs_i_data_run(k->fs, pb, len)) {
                problem(k, "a bad extent in inode", ino);
                e->bad = 1;
                return;
            }
            e->started = 1;
            e->last_end = lb + len;
            for (uint32_t j = 0; j < len; j++) own(k, pb + j, "an extent outside the volume in inode");
            e->blocks += len;
            continue;
        }
        uint64_t child = le64(ent + 16 * i + 8);
        struct held h;
        if (c2fs_i_node_get(k->fs, child, EXTN_MAGIC, ino, depth - 1, &h)) {
            problem(k, "a bad extent node in inode", ino);
            e->bad = 1;
            return;
        }
        own(k, child, "extent node");
        e->blocks++;
        uint8_t *copy = k->alloc(C2FS_BS);
        if (!copy) {
            c2fs_i_put(k->fs, &h);
            problem(k, "fsck: out of memory", ~0ull);
            e->bad = 1;
            return;
        }
        mcopy(copy, h.d, C2FS_BS);
        c2fs_i_put(k->fs, &h);
        /* Its first logical block must be the parent's entry's. */
        if (le16(copy + 26) && depth - 1 == 0 && le64(copy + 32) != le64(ent + 16 * i)) {
            problem(k, "an extent index entry's first block isn't its child's, inode", ino);
        }
        ext_list(k, ino, copy + 32, le16(copy + 26), depth - 1, e);
        k->free(copy);
    }
}

static void check_extents(struct ck *k, const struct c2fs_inode *n) {
    const uint8_t *a = n->area;
    unsigned depth = le16(a + 2), count = le16(a + 4), max = le16(a + 6);
    if (le16(a) != EX_MAGIC || depth > MAX_DEPTH || max != (depth ? ROOT_INDEX_MAX : ROOT_EXT_MAX) || count > max) {
        problem(k, "a bad extent root in inode", n->ino);
        return;
    }
    struct ewalk e = { 0, 0, 0, 0 };
    ext_list(k, n->ino, a + 8, count, depth, &e);
    if (!e.bad && e.blocks != n->blocks) problem(k, "the block count is wrong for inode", n->ino);
}

/* ---- directories ---- */

struct dwalk {
    uint64_t last_leaf;           /* the leaf before, in key order (its next must be the next leaf) */
    uint64_t blocks, entries;
    struct key last;
    int have_last, bad;
};

static void push(struct ck *k, uint64_t ino, uint64_t parent) {
    if (k->nstack + 2 > k->stack_cap) {
        uint64_t cap = k->stack_cap ? k->stack_cap * 2 : 256;
        uint64_t *s = k->alloc(cap * sizeof *s);
        if (!s) {
            problem(k, "fsck: out of memory", ~0ull);
            return;
        }
        if (k->nstack) mcopy(s, k->stack, k->nstack * sizeof *s);
        if (k->stack) k->free(k->stack);
        k->stack = s;
        k->stack_cap = cap;
    }
    k->stack[k->nstack++] = ino;
    k->stack[k->nstack++] = parent;
}

static void link_leaf(struct ck *k, uint64_t owner, uint64_t leaf, struct dwalk *d) {
    if (d->last_leaf) {
        struct held h;
        if (blk_get(k, d->last_leaf, &h)) {
            d->bad = 1;
            return;
        }
        if (le64(h.d + 32) != leaf) problem(k, "a leaf's next isn't the leaf after it, directory", owner);
        c2fs_i_put(k->fs, &h);
    }
    d->last_leaf = leaf;
}

/* A directory node and what is below it: its first key in *first. */
static void dir_node(struct ck *k, const struct c2fs_inode *dir, uint64_t blk, unsigned depth, struct dwalk *d,
                     struct key *first) {
    struct held h;
    int r = depth ? c2fs_i_node_get(k->fs, blk, DIRN_MAGIC, dir->ino, depth, &h)
                  : c2fs_i_leaf_get(k->fs, blk, dir->ino, &h);
    if (r) {
        problem(k, "a bad directory node in directory", dir->ino);
        d->bad = 1;
        return;
    }
    own(k, blk, "directory node");
    d->blocks++;
    uint8_t *copy = k->alloc(C2FS_BS);
    if (!copy) {
        c2fs_i_put(k->fs, &h);
        problem(k, "fsck: out of memory", ~0ull);
        d->bad = 1;
        return;
    }
    mcopy(copy, h.d, C2FS_BS);
    c2fs_i_put(k->fs, &h);
    unsigned cnt = le16(copy + 26);
    if (!depth) {
        link_leaf(k, dir->ino, blk, d);
        int fold = !!(dir->flags & C2FS_F_FOLD);
        for (unsigned i = 0; i < cnt; i++) {
            const uint8_t *rec = copy + le16(copy + 40 + 2 * i);
            struct key rk = { le64(rec), le32(rec + 8) };
            if (i == 0) *first = rk;
            if (d->have_last && !key_lt(d->last, rk)) {
                problem(k, "keys out of order in directory", dir->ino);
                d->bad = 1;
            }
            d->last = rk;
            d->have_last = 1;
            /* The key must be the name's. */
            uint64_t want;
            uint16_t nl = le16(rec + 14);
            struct c2fs_inode tmp = *dir;
            tmp.flags = fold ? C2FS_F_FOLD : 0;
            if (c2fs_i_name_key(k->fs, &tmp, (const char *)rec + 24, nl, &want) || want != rk.hash)
                problem(k, "an entry's hash isn't its name's, directory", dir->ino);
            uint16_t t = le16(rec + 12);
            uint64_t child = le64(rec + 16);
            if (child < 2 || child > k->fs->sb.inodes || (t != C2O_T_FILE && t != C2O_T_DIR && t != C2O_T_LINK)) {
                problem(k, "an entry names no inode, directory", dir->ino);
                continue;
            }
            push(k, child, dir->ino);
            push(k, t, 0);                                 /* the type its entry says, as a second pair */
            d->entries++;
        }
    } else {
        for (unsigned i = 0; i < cnt && !d->bad; i++) {
            const uint8_t *e = copy + 40 + 24 * i;
            struct key ek = { le64(e), le32(e + 8) }, ck;
            if (i == 0) *first = ek;
            dir_node(k, dir, le64(e + 16), depth - 1, d, &ck);
            if (!d->bad && (ck.hash != ek.hash || ck.seq != ek.seq))
                problem(k, "a separator isn't its child's first key, directory", dir->ino);
        }
    }
    k->free(copy);
}

static void check_dir(struct ck *k, const struct c2fs_inode *n) {
    uint64_t root = le64(n->area), entries = le64(n->area + 16);
    unsigned depth = le16(n->area + 8);
    struct dwalk d = { 0, 0, 0, { 0, 0 }, 0, 0 };
    if (root) {
        if (depth > MAX_DEPTH) {
            problem(k, "a directory too deep:", n->ino);
            return;
        }
        struct key f;
        dir_node(k, n, root, depth, &d, &f);
        if (!d.bad && d.last_leaf) {
            struct held h;
            if (!blk_get(k, d.last_leaf, &h)) {
                if (le64(h.d + 32)) problem(k, "the last leaf's next isn't 0, directory", n->ino);
                c2fs_i_put(k->fs, &h);
            }
        }
    }
    if (d.bad) return;
    if (d.entries != entries || entries != n->size) problem(k, "the entry count is wrong for directory", n->ino);
    if (d.blocks != n->blocks) problem(k, "the block count is wrong for directory", n->ino);
}

/* ---- inodes ---- */

static void walk(struct ck *k) {
    while (k->nstack >= 4) {                             /* (ino, parent, type its entry says, 0) */
        k->nstack -= 4;
        uint64_t ino = k->stack[k->nstack], parent = k->stack[k->nstack + 1], type = k->stack[k->nstack + 2];
        struct c2fs_inode n;
        if (c2fs_iget(k->fs, ino, &n)) {
            problem(k, "an entry names a free or bad inode:", ino);
            continue;
        }
        if (n.type != type) problem(k, "an entry's type isn't its inode's, inode", ino);
        if (parent) {
            k->nlinks[ino]++;
            setbit(k->nl_set, ino);
        }
        if (n.type == C2O_T_DIR && parent && le64(n.area + 24) != parent)
            problem(k, "a directory's parent isn't the directory naming it:", ino);
        if (bit(k->reach, ino)) continue;
        setbit(k->reach, ino);
        if (n.type == C2O_T_DIR) check_dir(k, &n);
        else if (n.type == C2O_T_LINK && (n.flags & C2FS_F_INLINE)) {
            if (!n.size || n.size > C2FS_INLINE_MAX) problem(k, "an inline link's length, inode", ino);
            if (n.blocks) problem(k, "the block count is wrong for inode", ino);
        } else {
            check_extents(k, &n);
        }
    }
}

int c2fs_fsck(struct c2fs *fs, void *(*alloc)(size_t), void (*free_fn)(void *), char *msgs, size_t cap) {
    struct ck k = { 0 };
    k.fs = fs;
    k.alloc = alloc;
    k.free = free_fn;
    k.msgs = msgs;
    k.cap = cap;
    if (cap) msgs[0] = 0;
    const struct c2fs_sb *s = &fs->sb;
    uint64_t L = s->blocks, I = s->inodes;
    k.owned = alloc((L + 7) / 8);
    k.used_i = alloc((I + 8) / 8 + 1);
    k.reach = alloc((I + 8) / 8 + 1);
    k.nl_set = alloc((I + 8) / 8 + 1);
    k.nlinks = alloc((I + 1) * sizeof(uint32_t));
    if (!k.owned || !k.used_i || !k.reach || !k.nl_set || !k.nlinks) {
        problem(&k, "fsck: out of memory", ~0ull);
        goto out;
    }
    mzero(k.owned, (L + 7) / 8);                                /* alloc needn't zero */
    mzero(k.used_i, (I + 8) / 8 + 1);
    mzero(k.reach, (I + 8) / 8 + 1);
    mzero(k.nl_set, (I + 8) / 8 + 1);
    mzero(k.nlinks, (I + 1) * sizeof(uint32_t));
    if (s->jtail != s->jhead) problem(&k, "the journal has records to replay", ~0ull);
    /* The backup superblock. */
    {
        struct held p, b;
        if (blk_get(&k, 1, &p)) problem(&k, "can't read the superblock", ~0ull);
        else {
            if (blk_get(&k, L - 1, &b)) problem(&k, "can't read the backup superblock", ~0ull);
            else {
                struct c2fs t = *fs;
                if (c2fs_i_check_sb(&t, b.d, L - 1)) problem(&k, "the backup superblock is bad", ~0ull);
                else {
                    static const uint16_t offs[][2] = { { 40, 32 }, { 64, 8 }, { 80, 4 }, { 136, 64 } };
                    for (unsigned i = 0; i < sizeof offs / sizeof offs[0]; i++)
                        for (unsigned j = 0; j < offs[i][1]; j++)
                            if (p.d[offs[i][0] + j] != b.d[offs[i][0] + j]) {
                                problem(&k, "the backup superblock differs at byte", offs[i][0] + j);
                                i = 99;
                                break;
                            }
                }
                c2fs_i_put(fs, &b);
            }
            c2fs_i_put(fs, &p);
        }
    }
    for (uint64_t b = 0; b < s->group0; b++) own(&k, b, "volume block");
    own(&k, L - 1, "backup superblock");
    uint64_t fb_total = 0, fi_total = 0;
    uint32_t *dirs = alloc(s->groups * sizeof(uint32_t) + 4);
    if (!dirs) {
        problem(&k, "fsck: out of memory", ~0ull);
        goto out;
    }
    uint8_t num[8];
    for (uint64_t g = 0; g < s->groups; g++) {
        uint64_t gs = c2fs_i_group_start(fs, g), nb = c2fs_i_group_blocks(fs, g);
        uint32_t fb, fi, dn;
        if (c2fs_i_gd(fs, g, &fb, &fi, &dn)) {
            problem(&k, "a bad group descriptor:", g);
            continue;
        }
        dirs[g] = dn;
        struct held gd, bm, im;
        if (blk_get(&k, 2 + g / 64, &gd)) continue;
        const uint8_t *e = gd.d + (g % 64) * 64;
        if (le64(e) != gs || le64(e + 8) != gs + 1 || le64(e + 16) != gs + 2 || le32(e + 24) != nb)
            problem(&k, "group descriptor places, group", g);
        uint32_t bcrc = le32(e + 40), icrc = le32(e + 44);
        c2fs_i_put(fs, &gd);
        if (blk_get(&k, gs, &bm)) continue;
        if (blk_get(&k, gs + 1, &im)) {
            c2fs_i_put(fs, &bm);
            continue;
        }
        st64(num, gs);
        if (crc32c(crc32c(fs->seed, num, 8), bm.d, C2FS_BS) != bcrc) problem(&k, "block bitmap checksum, group", g);
        st64(num, gs + 1);
        if (crc32c(crc32c(fs->seed, num, 8), im.d, C2FS_BS) != icrc) problem(&k, "inode bitmap checksum, group", g);
        uint32_t cfb = 0, cfi = 0;
        for (uint32_t i = 0; i < s->ipg; i++) {
            if (bit(im.d, i)) setbit(k.used_i, g * s->ipg + i + 1);
            else cfi++;
        }
        for (uint32_t i = s->ipg; i < C2FS_BS * 8; i++)
            if (bit(im.d, i)) {
                problem(&k, "inode bitmap bits past the last inode, group", g);
                break;
            }
        for (uint32_t i = (uint32_t)nb; i < C2FS_BS * 8; i++)
            if (!bit(bm.d, i)) {
                problem(&k, "block bitmap bits past the group's end not set, group", g);
                break;
            }
        for (uint32_t i = 0; i < nb; i++) cfb += !bit(bm.d, i);
        if (cfb != fb || cfi != fi) problem(&k, "the descriptor's free counts aren't the bitmaps', group", g);
        fb_total += fb;
        fi_total += fi;
        c2fs_i_put(fs, &bm);
        c2fs_i_put(fs, &im);
        for (uint64_t b = 0; b < 2 + s->itable; b++) own(&k, gs + b, "group metadata");
    }
    /* Everything named from the root. */
    push(&k, s->root, s->root);
    push(&k, C2O_T_DIR, 0);
    walk(&k);
    k.nlinks[s->root] = 1;
    setbit(k.nl_set, s->root);
    /* The orphan list. */
    {
        uint64_t o = s->orphan, steps = 0;
        while (o && steps <= I) {
            steps++;
            struct c2fs_inode n;
            if (c2fs_iget(fs, o, &n)) {
                problem(&k, "the orphan list names a free or bad inode:", o);
                o = 0;
                break;
            }
            if (!n.nlink) {
                if (bit(k.reach, o)) {
                    problem(&k, "an orphan has names:", o);
                    o = 0;
                    break;
                }
                push(&k, o, 0);
                push(&k, n.type, 0);
                walk(&k);
                k.nlinks[o] = 0;
                setbit(k.nl_set, o);
            } else if (!bit(k.reach, o)) {
                problem(&k, "an orphan says it has names but none was found:", o);
                o = 0;
                break;
            }
            o = n.orphan;
        }
        if (o) problem(&k, "the orphan list loops", ~0ull);
    }
    if (!(s->incompat & INCOMPAT_RECOVER) && (fb_total != s->free_blocks || fi_total != s->free_inodes))
        problem(&k, "the superblock's free counts aren't the descriptors'", ~0ull);
    for (uint64_t g = 0; g < s->groups; g++) {
        uint32_t seen = 0;
        for (uint64_t i = g * s->ipg + 1; i <= (g + 1) * s->ipg; i++) {
            if (!bit(k.reach, i)) continue;
            struct c2fs_inode n;
            if (!c2fs_iget(fs, i, &n) && n.type == C2O_T_DIR) seen++;
        }
        if (seen != dirs[g]) problem(&k, "the descriptor's directory count is wrong, group", g);
    }
    free_fn(dirs);
    for (uint64_t i = 2; i <= I; i++) {
        if (bit(k.nl_set, i)) {
            struct c2fs_inode n;
            if (!c2fs_iget(fs, i, &n) && n.nlink != k.nlinks[i]) problem(&k, "the link count is wrong for inode", i);
        }
        if (bit(k.reach, i) != bit(k.used_i, i)) {
            problem(&k, bit(k.reach, i) ? "an inode in use is marked free:" : "an inode marked used is unreachable:", i);
        }
    }
    if (!bit(k.used_i, 1)) problem(&k, "inode 1 isn't marked used", ~0ull);
    for (uint64_t g = 0; g < s->groups; g++) {
        uint64_t gs = c2fs_i_group_start(fs, g), nb = c2fs_i_group_blocks(fs, g);
        struct held bm;
        if (blk_get(&k, gs, &bm)) continue;
        for (uint64_t i = 0; i < nb; i++)
            if (bit(bm.d, i) != bit(k.owned, gs + i)) {
                problem(&k, bit(bm.d, i) ? "a block marked used holds nothing:" : "a block in use is marked free:",
                        gs + i);
                break;
            }
        c2fs_i_put(fs, &bm);
    }
out:
    if (k.owned) free_fn(k.owned);
    if (k.used_i) free_fn(k.used_i);
    if (k.reach) free_fn(k.reach);
    if (k.nl_set) free_fn(k.nl_set);
    if (k.nlinks) free_fn(k.nlinks);
    if (k.stack) free_fn(k.stack);
    return k.problems;
}
