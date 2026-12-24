/* Host tests for c2fs read-write (disk lane D5, decision 027): the
 * writer, journal, orphan list and checker (kernel/fs/c2fs_write.c,
 * c2fs_journal.c, c2fs_fsck.c) on empty volumes tools/c2fs.py makes.
 *
 * - Random operations (create, mkdir, symlink, write, truncate, link,
 *   remove, rename, setattr, files held open while removed, sync,
 *   checkpoint, remount) against a model, the whole tree compared with it
 *   often; at the end the C checker and tools/c2fs.py fsck both pass.
 * - Crashes: on the crash disk, at random device writes, the disk as a
 *   power cut could leave it (writes lost, reordered, torn by sector) is
 *   mounted again: the journal replays, the checker passes, and the tree
 *   is exactly the tree of a commit at least as new as the last one that
 *   was durable (so everything synced is there). Some of those images go
 *   to tools/c2fs.py fsck too, which replays the journal itself.
 * - Full volumes (ENOSPC, then room again), a full journal (commits and
 *   checkpoints on their own), orphans finished at mount, rename's rules.
 * Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "bcache.h"
#include "c2fs.h"
#include "c2fs_rw.h"
#include "c2o_abi.h"
#include "check.h"
#include "crashdisk.h"
#include "fold.h"
#include <stdio.h>

#define BS 4096
static const char *DIR_;          /* where the images are */

/* ---- randomness ---- */
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) {
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return rng;
}
static uint64_t below(uint64_t n) { return n ? rnd() % n : 0; }

/* ---- the device: a crash disk, or flat memory for big volumes ---- */
struct dev {
    struct crashdisk cd;
    uint8_t *flat;
    uint64_t nblocks;
    int use_cd;
    void (*before_write)(struct dev *d);   /* the crash test's hook */
};

static int d_read(void *p, uint64_t blk, void *buf) {
    struct dev *d = p;
    if (blk >= d->nblocks) return C2O_EIO;
    if (d->use_cd) return cd_read(&d->cd, blk, buf) ? C2O_EIO : 0;
    memcpy(buf, d->flat + blk * BS, BS);
    return 0;
}
static int d_write(void *p, uint64_t blk, const void *buf) {
    struct dev *d = p;
    if (blk >= d->nblocks) return C2O_EIO;
    if (d->before_write) d->before_write(d);
    if (d->use_cd) return cd_write(&d->cd, blk, buf) ? C2O_EIO : 0;
    memcpy(d->flat + blk * BS, buf, BS);
    return 0;
}
static int d_flush(void *p) {
    struct dev *d = p;
    if (d->use_cd) cd_flush(&d->cd);
    return 0;
}
static void e_lock(void *e) { (void)e; }
static uint32_t e_seq(void *e) { (void)e; return 0; }
static void e_wait(void *e, uint32_t s) { (void)e; (void)s; CHECK(!"waited: nothing can wake a single thread"); }
static void e_wake(void *e) { (void)e; }
static int bugs;
static void e_bug(void *e, const char *what) { (void)e; fprintf(stderr, "bcache bug: %s\n", what); bugs++; }

struct cache {
    struct bcache c;
    struct bbuf *bufs;
    struct bbuf **hash;
    uint8_t *data;
};
static void cache_open(struct cache *k, struct dev *d, uint32_t nbuf) {
    k->bufs = calloc(nbuf, sizeof *k->bufs);
    k->hash = calloc(nbuf, sizeof *k->hash);
    k->data = malloc((size_t)nbuf * BS);
    for (uint32_t i = 0; i < nbuf; i++) k->bufs[i].data = k->data + (size_t)i * BS;
    struct bc_ops ops = { d, d_read, d_write, d_flush, 0, e_lock, e_lock, e_seq, e_wait, e_wake, e_bug };
    CHECK(bc_init(&k->c, ops, BS, nbuf, k->bufs, k->hash, nbuf) == 0);
}
static void cache_close(struct cache *k) {
    free(k->bufs);
    free(k->hash);
    free(k->data);
}

static uint8_t *load_image(const char *name, uint64_t *nblocks) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", DIR_, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "test_c2fs_rw: can't open %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *img = malloc((size_t)n);
    if (fread(img, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    *nblocks = (uint64_t)n / BS;
    return img;
}

static void dev_open(struct dev *d, const uint8_t *img, uint64_t nblocks, int use_cd) {
    memset(d, 0, sizeof *d);
    d->nblocks = nblocks;
    d->use_cd = use_cd;
    if (use_cd) {
        struct cd_mem m = { malloc, free };
        CHECK(cd_init(&d->cd, BS, nblocks, m) == 0);
        cd_restart(&d->cd, img);
    } else {
        d->flat = malloc(nblocks * BS);
        memcpy(d->flat, img, nblocks * BS);
    }
}
static void dev_close(struct dev *d) {
    if (d->use_cd) cd_fini(&d->cd);
    free(d->flat);
}
static const uint8_t *dev_image(struct dev *d) { return d->use_cd ? d->cd.current : d->flat; }

/* ---- the env ---- */
static int64_t clock_ns = 1700000000000000000ll;
static int fail_every;                    /* t_alloc fails about one call in this many (0: never) */
static uint64_t fails_given;
static void *t_alloc(void *c, size_t n) {
    (void)c;
    if (fail_every && rnd() % (uint64_t)fail_every == 0) {
        fails_given++;
        return 0;
    }
    return calloc(1, n);
}
static void t_free(void *c, void *p) { (void)c; free(p); }
static int64_t t_now(void *c) { (void)c; return clock_ns += 1000; }
static void *f_alloc(size_t n) {                     /* dirty memory: the checker must not need zeros */
    void *p = malloc(n);
    if (p) memset(p, 0xa5, n);
    return p;
}

/* ---- reading the tree through the reader only (safe inside a commit) ---- */
static uint64_t fnv(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}
static int copy_out(void *c, uint64_t at, const void *src, size_t n) {
    memcpy((uint8_t *)c + at, src, n);
    return 0;
}

/* A digest of everything named from the root: names, types, sizes, link counts, contents, targets. */
static uint64_t digest_dir(struct c2fs *fs, const struct c2fs_inode *dir, uint64_t h, int depth) {
    struct c2fs_cursor cur;
    memset(&cur, 0, sizeof cur);
    char name[C2FS_NAME_MAX + 1];
    uint16_t nl, type;
    uint64_t ino;
    int r;
    while ((r = c2fs_next(fs, dir, &cur, name, &nl, &ino, &type)) == 1) {
        h = fnv(h, name, nl);
        h = fnv(h, &type, sizeof type);
        struct c2fs_inode n;
        if (c2fs_iget(fs, ino, &n)) return h ^ 0xdead;
        h = fnv(h, &n.nlink, sizeof n.nlink);
        h = fnv(h, &n.size, sizeof n.size);
        if (n.type == C2O_T_DIR) {
            if (depth < 64) h = digest_dir(fs, &n, h, depth + 1);
        } else if (n.type == C2O_T_LINK) {
            char t[4096];
            long l = c2fs_readlink(fs, &n, t, sizeof t);
            h = fnv(h, t, l > 0 ? (size_t)l : 0);
        } else {
            uint8_t *buf = malloc(n.size + 1);
            long got = c2fs_read(fs, &n, 0, n.size, copy_out, buf);
            if (got != (long)n.size) h ^= 0xbad;
            h = fnv(h, buf, n.size);
            free(buf);
        }
    }
    return r < 0 ? h ^ 0xe10 : h;
}
static uint64_t digest(struct c2fs *fs) {
    struct c2fs_inode root;
    if (c2fs_iget(fs, C2FS_ROOT, &root)) return 1;
    return digest_dir(fs, &root, 0xcbf29ce484222325ull, 0);
}

static int fsck_ok(struct c2fs *fs, const char *what) {
    char msgs[4096];
    int p = c2fs_fsck(fs, f_alloc, free, msgs, sizeof msgs);
    if (p) fprintf(stderr, "%s: fsck found %d problem(s):\n%s", what, p, msgs);
    return p == 0;
}

/* The Python tool's fsck over an image in memory (it replays a journal itself). */
static int py_fsck(const uint8_t *img, uint64_t nblocks, const char *tag) {
    char path[512], cmd[1200];
    snprintf(path, sizeof path, "%s/rw-%s.img", DIR_, tag);
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(img, BS, nblocks, f);
    fclose(f);
    snprintf(cmd, sizeof cmd, "python3 tools/c2fs.py fsck %s > %s.out 2>&1", path, path);
    int r = system(cmd);
    if (r) {
        snprintf(cmd, sizeof cmd, "cat %s.out >&2", path);
        if (system(cmd)) {}
        return 0;
    }
    remove(path);
    snprintf(cmd, sizeof cmd, "%s.out", path);
    remove(cmd);
    return 1;
}

/* ---- the model ---- */
struct minode;
struct ment {
    char name[C2FS_NAME_MAX + 1];
    size_t len;
    struct minode *ino;
};
struct minode {
    uint16_t type;
    uint64_t num;                 /* the c2fs inode */
    uint8_t *data;
    size_t size, cap;
    char target[4096];
    size_t tlen;
    uint32_t nlink, mode;
    struct ment *e;               /* a directory's entries */
    int ne, cape;
    struct minode *parent;
    int held;                     /* c2inos held for it */
    int dead;                     /* freed: memory kept for the end */
};

static int fold_vol;
static struct minode *mroot;
static struct minode **all;
static int nall, capall;

static struct minode *mnew(uint16_t type) {
    struct minode *m = calloc(1, sizeof *m);
    m->type = type;
    m->nlink = 1;
    if (nall == capall) {
        capall = capall ? capall * 2 : 64;
        all = realloc(all, capall * sizeof *all);
    }
    all[nall++] = m;
    return m;
}
static void mfree_all(void) {
    for (int i = 0; i < nall; i++) {
        free(all[i]->data);
        free(all[i]->e);
        free(all[i]);
    }
    free(all);
    all = 0;
    nall = capall = 0;
}

static int same_name(const char *a, size_t al, const char *b, size_t bl) {
    if (!fold_vol) return al == bl && !memcmp(a, b, al);
    char fa[FOLD_OUT_MAX(C2FS_NAME_MAX)], fb[FOLD_OUT_MAX(C2FS_NAME_MAX)];
    int la = fold_name(a, al, fa, sizeof fa), lb = fold_name(b, bl, fb, sizeof fb);
    return la >= 0 && la == lb && !memcmp(fa, fb, (size_t)la);
}
static int mfind(struct minode *d, const char *name, size_t len) {
    for (int i = 0; i < d->ne; i++)
        if (same_name(d->e[i].name, d->e[i].len, name, len)) return i;
    return -1;
}
static void madd(struct minode *d, const char *name, size_t len, struct minode *m) {
    if (d->ne == d->cape) {
        d->cape = d->cape ? d->cape * 2 : 8;
        d->e = realloc(d->e, d->cape * sizeof *d->e);
    }
    memcpy(d->e[d->ne].name, name, len);
    d->e[d->ne].name[len] = 0;
    d->e[d->ne].len = len;
    d->e[d->ne].ino = m;
    d->ne++;
}
static void mdel(struct minode *d, int i) {
    d->e[i] = d->e[--d->ne];
}
static int under(struct minode *d, struct minode *anc) {   /* d is anc or below it */
    for (int k = 0; d && k < 1000; k++, d = d->parent)
        if (d == anc) return 1;
    return 0;
}
static void mwrite(struct minode *m, uint64_t off, const uint8_t *p, size_t n) {
    if (off + n > m->cap) {
        size_t cap = (off + n) * 2;
        m->data = realloc(m->data, cap);
        memset(m->data + m->cap, 0, cap - m->cap);
        m->cap = cap;
    }
    memcpy(m->data + off, p, n);
    if (off + n > m->size) m->size = off + n;
}
static void mtrunc(struct minode *m, uint64_t size) {
    if (size > m->cap) {
        m->data = realloc(m->data, size);
        memset(m->data + m->cap, 0, size - m->cap);
        m->cap = size;
    }
    if (size < m->size) memset(m->data + size, 0, m->size - size);
    m->size = size;
}

/* ---- the volume under test ---- */
struct vol {
    struct dev dev;
    struct cache cache;
    struct c2w *w;
    uint32_t nbuf;
    struct c2w_env env;
};

static int vmount(struct vol *v, unsigned flags) {
    cache_open(&v->cache, &v->dev, v->nbuf);
    int r = c2w_mount(&v->w, &v->cache.c, v->dev.nblocks, v->env, flags);
    if (r) cache_close(&v->cache);
    return r;
}
static int vunmount(struct vol *v) {
    int r = c2w_unmount(v->w);
    v->w = 0;
    CHECK(bc_dirty_count(&v->cache.c) == 0 || r);
    cache_close(&v->cache);
    return r;
}

static int io_get(void *ctx, uint64_t blk, const uint8_t **data, void **hold, uint32_t **mark) {
    struct bbuf *b;
    int r = bc_get(ctx, blk, 1, &b);
    if (r) return r;
    *data = b->data;
    *hold = b;
    *mark = &b->mark;
    return 0;
}
static void io_put(void *ctx, void *hold) { bc_put(ctx, hold); }

/* A clean volume: opens read-only, fsck passes; its digest in *dg. */
static int clean_check(struct dev *d, const char *what, uint64_t *dg) {
    struct cache k;
    cache_open(&k, d, 64);
    struct c2fs fs;
    int r = c2fs_open(&fs, (struct c2fs_io){ &k.c, io_get, io_put }, d->nblocks);
    int ok = r == 0 && fsck_ok(&fs, what);
    if (r) fprintf(stderr, "%s: c2fs_open %d\n", what, r);
    if (ok && dg) *dg = digest(&fs);
    cache_close(&k);
    return ok;
}

/* ---- comparing the volume with the model ---- */
static int cmp_failed;
#define TCHECK(c) do { CHECK(c); if (!(c)) cmp_failed++; } while (0)

static void compare_file(struct vol *v, struct c2ino *ip, struct minode *m) {
    TCHECK(ip->in.size == m->size);
    TCHECK(ip->in.nlink == m->nlink);
    if (ip->in.size != m->size) return;
    uint8_t *buf = malloc(m->size + 1);
    long got = c2fs_read(c2w_fs(v->w), &ip->in, 0, m->size, copy_out, buf);
    TCHECK(got == (long)m->size);
    TCHECK(!m->size || !memcmp(buf, m->data, m->size));
    free(buf);
}

static void compare_dir(struct vol *v, struct c2ino *dir, struct minode *md, int depth) {
    struct c2fs *fs = c2w_fs(v->w);
    struct c2fs_cursor cur;
    memset(&cur, 0, sizeof cur);
    char name[C2FS_NAME_MAX + 1];
    uint16_t nl, type;
    uint64_t ino;
    int n = 0, r;
    TCHECK(dir->in.size == (uint64_t)md->ne);
    while ((r = c2fs_next(fs, &dir->in, &cur, name, &nl, &ino, &type)) == 1) {
        n++;
        int i = -1;
        for (int k = 0; k < md->ne; k++)
            if (md->e[k].len == nl && !memcmp(md->e[k].name, name, nl)) i = k;
        TCHECK(i >= 0);
        if (i < 0) continue;
        struct minode *m = md->e[i].ino;
        TCHECK(m->num == ino && m->type == type);
        struct c2ino *ip;
        if (c2w_iget(v->w, ino, &ip)) {
            TCHECK(0);
            continue;
        }
        if (m->type == C2O_T_DIR) {
            TCHECK(ip->in.nlink == 1);
            if (depth < 40) compare_dir(v, ip, m, depth + 1);
        } else if (m->type == C2O_T_LINK) {
            char t[4096];
            long l = c2fs_readlink(fs, &ip->in, t, sizeof t);
            TCHECK(l == (long)m->tlen && !memcmp(t, m->target, m->tlen));
            TCHECK(ip->in.nlink == m->nlink);
        } else {
            compare_file(v, ip, m);
        }
        c2w_iput(v->w, ip);
    }
    TCHECK(r == 0);
    TCHECK(n == md->ne);
}

static void compare_all(struct vol *v) {
    struct c2ino *root;
    if (c2w_iget(v->w, C2FS_ROOT, &root)) {
        TCHECK(0);
        return;
    }
    compare_dir(v, root, mroot, 0);
    c2w_iput(v->w, root);
}

/* ---- random operations ---- */
static char NAMECH[] = "abcABC_x";
static size_t rand_name(char *out) {
    size_t len = below(10) < 8 ? 1 + below(4) : 60 + below(196);
    if (len > C2FS_NAME_MAX) len = C2FS_NAME_MAX;
    for (size_t i = 0; i < len; i++) out[i] = NAMECH[below(sizeof NAMECH - 1)];
    return len;
}

struct held {
    struct c2ino *ip;
    struct minode *m;
};
static struct held held_list[16];
static int nheld;

static struct minode *pick(uint16_t type) {   /* a random live, named node of a type (0: any but the root) */
    struct minode *c[4096];
    int n = 0;
    for (int i = 0; i < nall && n < 4096; i++) {
        struct minode *m = all[i];
        if (m->dead || (!m->nlink && m != mroot)) continue;
        if (type && m->type != type) continue;
        if (!type && m == mroot) continue;
        c[n++] = m;
    }
    return n ? c[below(n)] : 0;
}
/* A random name of m in some directory: the directory and the index. */
static struct minode *name_of(struct minode *m, int *idx) {
    for (int tries = 0; tries < 2; tries++)
        for (int i = 0; i < nall; i++) {
            struct minode *d = all[(i + (int)below(nall)) % nall];
            if (d->type != C2O_T_DIR || d->dead || (!d->nlink && d != mroot)) continue;
            for (int k = 0; k < d->ne; k++)
                if (d->e[k].ino == m) {
                    *idx = k;
                    return d;
                }
        }
    return 0;
}

static struct c2ino *iget(struct vol *v, struct minode *m) {
    struct c2ino *ip = 0;
    int r = c2w_iget(v->w, m->num, &ip);
    CHECK(r == 0);
    return r ? 0 : ip;
}

static int copy_in(void *c, uint64_t at, void *dst, size_t n) {
    memcpy(dst, (const uint8_t *)c + at, n);
    return 0;
}

static int enospc_ok;             /* a small volume: ENOSPC is a fine answer */
static uint64_t ops_done[16];

static void op_create(struct vol *v, uint16_t type) {
    struct minode *d = pick(C2O_T_DIR);
    if (!d) return;
    char name[C2FS_NAME_MAX];
    size_t len = rand_name(name);
    struct c2ino *dir = iget(v, d), *ip = 0;
    if (!dir) return;
    struct c2w_new nw = { type, (uint16_t)(0600 + below(0100)), 10, 20, 0, 0 };
    char target[4096];
    if (type == C2O_T_LINK) {
        nw.target_len = below(3) ? 1 + below(150) : 153 + below(3900);
        for (size_t i = 0; i < nw.target_len; i++) target[i] = (char)('a' + below(26));
        nw.target = target;
    }
    int r = c2w_create(v->w, dir, name, len, &nw, &ip);
    int want = mfind(d, name, len) >= 0 ? C2O_EEXIST : 0;
    if (r == C2O_ENOSPC && enospc_ok && !want) {
        c2w_iput(v->w, dir);
        return;
    }
    TCHECK(r == want);
    if (!r) {
        struct minode *m = mnew(type);
        m->num = ip->in.ino;
        m->mode = nw.mode;
        if (type == C2O_T_DIR) m->parent = d;
        if (type == C2O_T_LINK) {
            memcpy(m->target, target, nw.target_len);
            m->tlen = nw.target_len;
        }
        madd(d, name, len, m);
        c2w_iput(v->w, ip);
        ops_done[0]++;
    }
    c2w_iput(v->w, dir);
}

static void op_write(struct vol *v, int crashsafe) {
    struct minode *m = pick(C2O_T_FILE);
    if (!m) return;
    uint64_t off = crashsafe ? m->size : (below(4) ? below(m->size + 1) : below(400000));
    size_t n = below(3) ? 1 + below(9000) : 1 + below(70000);
    uint8_t *buf = malloc(n);
    uint8_t b0 = (uint8_t)rnd();
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)(b0 + i * 7 + (i >> 9));
    struct c2ino *ip = iget(v, m);
    if (!ip) {
        free(buf);
        return;
    }
    long r = c2w_write(v->w, ip, off, n, copy_in, buf);
    if (r == C2O_ENOSPC && enospc_ok) r = 0;
    TCHECK(r >= 0 && (r == (long)n || enospc_ok));
    if (r > 0) {
        mwrite(m, off, buf, (size_t)r);
        ops_done[1]++;
    }
    c2w_iput(v->w, ip);
    free(buf);
}

static void op_truncate(struct vol *v, int crashsafe) {
    struct minode *m = pick(C2O_T_FILE);
    if (!m) return;
    uint64_t size = below(3) ? below(m->size + 1) : below(300000);
    if (crashsafe) size = size / BS * BS;
    if (crashsafe && size > m->size) size = m->size / BS * BS;
    struct c2ino *ip = iget(v, m);
    if (!ip) return;
    int r = c2w_truncate(v->w, ip, size);
    TCHECK(r == 0);
    if (!r) mtrunc(m, size);
    c2w_iput(v->w, ip);
    ops_done[2]++;
}

static void op_remove(struct vol *v) {
    struct minode *m = pick(0);
    if (!m) return;
    int i;
    struct minode *d = name_of(m, &i);
    if (!d) return;
    struct c2ino *dir = iget(v, d);
    if (!dir) return;
    int want = m->type == C2O_T_DIR && m->ne ? C2O_ENOTEMPTY : 0;
    int r = c2w_remove(v->w, dir, d->e[i].name, d->e[i].len);
    TCHECK(r == want);
    if (!r) {
        mdel(d, i);
        m->nlink--;
        if (!m->nlink && !m->held) m->dead = 1;
        ops_done[3]++;
    }
    c2w_iput(v->w, dir);
}

static void op_link(struct vol *v) {
    struct minode *m = pick(below(2) ? C2O_T_FILE : C2O_T_LINK);
    struct minode *d = pick(C2O_T_DIR);
    if (!m || !d) return;
    char name[C2FS_NAME_MAX];
    size_t len = rand_name(name);
    struct c2ino *dir = iget(v, d), *ip = iget(v, m);
    int want = mfind(d, name, len) >= 0 ? C2O_EEXIST : 0;
    int r = c2w_link(v->w, dir, name, len, ip);
    if (r == C2O_ENOSPC && enospc_ok && !want) r = want = -999;
    TCHECK(r == want);
    if (!r) {
        madd(d, name, len, m);
        m->nlink++;
        ops_done[4]++;
    }
    c2w_iput(v->w, ip);
    c2w_iput(v->w, dir);
}

static void op_rename(struct vol *v) {
    struct minode *m = pick(0);
    if (!m) return;
    int si;
    struct minode *od = name_of(m, &si);
    struct minode *nd = below(3) ? pick(C2O_T_DIR) : od;
    if (!od || !nd) return;
    char nname[C2FS_NAME_MAX + 1];
    size_t nlen;
    if (below(4) == 0 && nd->ne) {                      /* onto an existing name */
        int t = (int)below(nd->ne);
        nlen = nd->e[t].len;
        memcpy(nname, nd->e[t].name, nlen);
    } else if (below(6) == 0) {                          /* the same name, another spelling */
        nlen = od->e[si].len;
        memcpy(nname, od->e[si].name, nlen);
        for (size_t k = 0; k < nlen; k++)
            if (nname[k] >= 'a' && nname[k] <= 'c' && below(2)) nname[k] = (char)(nname[k] - 'a' + 'A');
        nd = od;
    } else {
        nlen = rand_name(nname);
    }
    unsigned flags = below(8) == 0 ? C2O_RENAME_NOREPLACE : 0;
    char oname[C2FS_NAME_MAX + 1];
    size_t olen = od->e[si].len;
    memcpy(oname, od->e[si].name, olen);
    /* What the model says. */
    int ti = mfind(nd, nname, nlen), want;
    struct minode *t = ti >= 0 ? nd->e[ti].ino : 0;
    if (t && od == nd && ti == si) want = 1;              /* respell */
    else if (t == m) want = 2;                            /* two names of one file */
    else if (t && (flags & C2O_RENAME_NOREPLACE)) want = C2O_EEXIST;
    else if (m->type == C2O_T_DIR && under(nd, m)) want = C2O_EINVAL;
    else if (t && m->type == C2O_T_DIR && t->type != C2O_T_DIR) want = C2O_ENOTDIR;
    else if (t && m->type != C2O_T_DIR && t->type == C2O_T_DIR) want = C2O_EISDIR;
    else if (t && t->type == C2O_T_DIR && t->ne) want = C2O_ENOTEMPTY;
    else want = 0;
    struct c2ino *a = iget(v, od), *b = iget(v, nd);
    int r = c2w_rename(v->w, a, oname, olen, b, nname, nlen, flags);
    c2w_iput(v->w, b);
    c2w_iput(v->w, a);
    TCHECK(r == (want > 0 ? 0 : want));
    if (r) return;
    ops_done[5]++;
    if (want == 2) return;
    if (want == 1) {
        memcpy(od->e[si].name, nname, nlen);
        od->e[si].name[nlen] = 0;
        od->e[si].len = nlen;
        return;
    }
    if (t) {
        ti = mfind(nd, nname, nlen);
        mdel(nd, ti);
        t->nlink--;
        if (!t->nlink && !t->held) t->dead = 1;
    }
    si = -1;
    for (int k = 0; k < od->ne; k++)
        if (od->e[k].ino == m && od->e[k].len == olen && !memcmp(od->e[k].name, oname, olen)) si = k;
    mdel(od, si);
    madd(nd, nname, nlen, m);
    if (m->type == C2O_T_DIR) m->parent = nd;
}

static void op_hold(struct vol *v) {
    if (nheld < 16 && below(2)) {
        struct minode *m = pick(C2O_T_FILE);
        if (!m) return;
        held_list[nheld].ip = iget(v, m);
        held_list[nheld].m = m;
        m->held++;
        nheld++;
    } else if (nheld) {
        int i = (int)below(nheld);
        struct held h = held_list[i];
        held_list[i] = held_list[--nheld];
        /* An orphan's contents are still there while it is held. */
        if (!h.m->nlink) compare_file(v, h.ip, h.m);
        c2w_iput(v->w, h.ip);
        h.m->held--;
        if (!h.m->nlink && !h.m->held) h.m->dead = 1;
    }
}
static void release_all(struct vol *v) {
    while (nheld) {
        struct held h = held_list[--nheld];
        c2w_iput(v->w, h.ip);
        h.m->held--;
        if (!h.m->nlink && !h.m->held) h.m->dead = 1;
    }
}

static void op_setattr(struct vol *v) {
    struct minode *m = pick(0);
    if (!m) return;
    struct c2ino *ip = iget(v, m);
    struct c2w_attr a = { C2O_SET_MODE | C2O_SET_MTIME, (uint32_t)below(07777), 0, 0, 0, 0, 12345, 0 };
    TCHECK(c2w_setattr(v->w, ip, &a) == 0);
    /* U1: the append-only attribute is C2FS_F_APPEND on the disk, never bit 4 */
    uint32_t keep = ip->in.flags;
    struct c2w_attr f = { .mask = C2O_SET_FLAGS, .flags = C2O_ATTR_APPEND | C2O_ATTR_SYSTEM };
    TCHECK(c2w_setattr(v->w, ip, &f) == 0);
    TCHECK((ip->in.flags & 0xfff) == (C2FS_F_APPEND | C2O_ATTR_SYSTEM) && !((ip->in.flags ^ keep) & ~0xfffu));
    TCHECK(c2fs_attr(ip->in.flags) == f.flags);
    f.flags = c2fs_attr(keep);
    TCHECK(c2w_setattr(v->w, ip, &f) == 0 && ip->in.flags == keep);
    TCHECK(ip->in.mode == a.mode && ip->in.mtime == 12345);
    c2w_iput(v->w, ip);
}

static void model_reset(struct vol *v) {
    mfree_all();
    nheld = 0;
    mroot = mnew(C2O_T_DIR);
    mroot->num = C2FS_ROOT;
    mroot->parent = mroot;
    (void)v;
}

/* One random operation. crashsafe: only what the crash test can compare
 * exactly (no overwriting data in place, block-aligned truncates). */
static int last_op, debug_each;
static void random_op(struct vol *v, int crashsafe) {
    last_op = (int)below(crashsafe ? 20 : 24);
    switch (last_op) {
    case 0: case 1: case 2: op_create(v, C2O_T_FILE); break;
    case 3: case 4: op_create(v, C2O_T_DIR); break;
    case 5: op_create(v, C2O_T_LINK); break;
    case 6: case 7: case 8: case 9: op_write(v, crashsafe); break;
    case 10: op_truncate(v, crashsafe); break;
    case 11: case 12: op_remove(v); break;
    case 13: case 14: op_rename(v); break;
    case 15: op_link(v); break;
    case 16: op_setattr(v); break;
    case 17: case 18: op_hold(v); break;
    case 19: if (below(4) == 0) { TCHECK(c2w_sync(v->w) == 0); } break;
    case 20: TCHECK(c2w_commit(v->w) == 0); break;
    case 21: TCHECK(c2w_checkpoint(v->w) == 0); break;
    default: op_write(v, 0); break;
    }
}

/* ---- 1. random operations against the model ---- */
static void test_random(const char *image, int fold, int nops, uint32_t nbuf, int use_cd) {
    uint64_t nb;
    uint8_t *img = load_image(image, &nb);
    struct vol v;
    memset(&v, 0, sizeof v);
    dev_open(&v.dev, img, nb, use_cd);
    free(img);
    v.nbuf = nbuf;
    v.env = (struct c2w_env){ 0, t_alloc, t_free, t_now, 0 };
    fold_vol = fold;
    enospc_ok = 1;                                       /* 136 MiB fills up too */
    cmp_failed = 0;
    memset(ops_done, 0, sizeof ops_done);
    model_reset(&v);
    CHECK(vmount(&v, 0) == 0);
    for (int i = 0; i < nops; i++) {
        random_op(&v, 0);
        if (c2w_readonly(v.w)) {
            fprintf(stderr, "%s: read-only after op %d\n", image, i);
            CHECK(0);
            break;
        }
        if (i % 500 == 499 || debug_each) {
            int before = cmp_failed;
            compare_all(&v);
            if (cmp_failed > before && debug_each) {
                fprintf(stderr, "%s: first mismatch after op %d (kind %d)\n", image, i, last_op);
                break;
            }
        }
        if (i % 2000 == 1999) {                          /* remount: everything must come back */
            release_all(&v);
            CHECK(vunmount(&v) == 0);
            CHECK(clean_check(&v.dev, image, 0));
            CHECK(vmount(&v, 0) == 0);
            compare_all(&v);
        }
        if (cmp_failed > 20) break;
    }
    release_all(&v);
    compare_all(&v);
    struct c2w_stats st;
    c2w_stats(v.w, &st);
    printf("  %s: %d ops; %llu commits, %llu checkpoints; ops: %llu create %llu write %llu trunc %llu rm %llu link "
           "%llu rename\n", image, nops, (unsigned long long)st.commits, (unsigned long long)st.checkpoints,
           (unsigned long long)ops_done[0], (unsigned long long)ops_done[1], (unsigned long long)ops_done[2],
           (unsigned long long)ops_done[3], (unsigned long long)ops_done[4], (unsigned long long)ops_done[5]);
    CHECK(vunmount(&v) == 0);
    CHECK(clean_check(&v.dev, image, 0));
    CHECK(py_fsck(dev_image(&v.dev), nb, image));
    dev_close(&v.dev);
    mfree_all();
}

/* ---- 2. crashes ---- */
#define MAXCOMMITS 4096
static uint64_t dg_commit[MAXCOMMITS];   /* the tree each commit makes durable */
static uint64_t dg_mount;
static int ncommit_started;
static struct vol *crash_vol;
static uint8_t *crash_img;
static int crash_armed, crash_taken, crash_lo, crash_hi;   /* allowed commit indexes; -1: the mount's tree */
static uint64_t base_commits;     /* commits the mount made */

static void on_commit(void *ctx, uint64_t seq) {
    (void)seq;
    struct vol *v = ctx;
    if (ncommit_started < MAXCOMMITS) dg_commit[ncommit_started] = digest(c2w_fs(v->w));
    ncommit_started++;
}

static void before_write(struct dev *d) {
    if (!crash_armed || crash_taken || below(crash_armed)) return;
    struct c2w_stats st;
    c2w_stats(crash_vol->w, &st);
    uint32_t n = cd_pending(&d->cd);
    uint8_t *fate = malloc(n + 1);
    uint32_t *torn = malloc((n + 1) * sizeof *torn), *order = malloc((n + 1) * sizeof *order);
    for (uint32_t i = 0; i < n; i++) {
        uint64_t x = below(10);
        fate[i] = x < 5 ? CD_KEPT : x < 8 ? CD_LOST : CD_TORN;
        torn[i] = (uint32_t)rnd() & 0xff;
        order[i] = i;
    }
    if (below(2))
        for (uint32_t i = n; i > 1; i--) {
            uint32_t j = (uint32_t)below(i), t = order[i - 1];
            order[i - 1] = order[j];
            order[j] = t;
        }
    cd_crash_ordered(&d->cd, crash_img, fate, torn, order);
    free(fate);
    free(torn);
    free(order);
    /* commits counts the durable ones (after their last flush) */
    crash_lo = (int)(st.commits - base_commits) - 1;
    crash_hi = ncommit_started - 1;
    crash_taken = 1;
}


static int n_replayed, n_orphans, n_py;

/* Mount the crash image, check what came back; 1 if all is well. */
static uint64_t n_grown;
static int recover(const uint8_t *img, uint64_t nb, int py, const char *tag) {
    struct vol r;
    memset(&r, 0, sizeof r);
    dev_open(&r.dev, img, nb, 1);
    r.nbuf = 256;
    r.env = (struct c2w_env){ 0, t_alloc, t_free, t_now, 0 };
    int ok = 1;
    n_py += py;
    if (py && !py_fsck(img, nb, tag)) {
        fprintf(stderr, "%s: tools/c2fs.py fsck refused the crash image\n", tag);
        ok = 0;
    }
    if (vmount(&r, 0)) {
        fprintf(stderr, "%s: the crash image doesn't mount\n", tag);
        dev_close(&r.dev);
        return 0;
    }
    if (c2w_readonly(r.w)) {
        fprintf(stderr, "%s: mounted read-only (recovery failed a check)\n", tag);
        ok = 0;
    }
    struct c2w_stats st;
    c2w_stats(r.w, &st);
    n_replayed += st.replayed > 0;
    n_orphans += st.orphans_done > 0;
    uint64_t got = digest(c2w_fs(r.w));
    int match = 0;
    if (crash_lo < 0 && got == dg_mount) match = 1;
    for (int i = crash_lo < 0 ? 0 : crash_lo; i <= crash_hi && i < MAXCOMMITS && !match; i++)
        if (got == dg_commit[i]) match = 1;
    if (!match) {
        fprintf(stderr, "%s: the tree after recovery is no committed tree in [%d, %d]\n", tag, crash_lo, crash_hi);
        ok = 0;
    }
    /* Every file grown by a few blocks reads zeros past its old size: no
     * old bytes survive past a size (a shrink cut short by the crash). */
    static uint8_t zb[3 * BS + 1];
    for (uint64_t ino = 2; ok && !c2w_readonly(r.w) && ino <= c2w_fs(r.w)->sb.inodes; ino++) {
        struct c2ino *ip;
        if (c2w_iget(r.w, ino, &ip)) continue;
        if (ip->in.type == C2O_T_FILE && ip->in.nlink) {
            uint64_t old = ip->in.size;
            if (c2w_truncate(r.w, ip, old + sizeof zb) == 0) {
                memset(zb, 0xee, sizeof zb);
                long got = c2fs_read(c2w_fs(r.w), &ip->in, old, sizeof zb, copy_out, zb);
                int zero = got == (long)sizeof zb;
                size_t bad_at = 0;
                for (size_t i = 0; zero && i < sizeof zb; i++)
                    if (zb[i]) zero = 0, bad_at = i;
                if (!zero) {
                    fprintf(stderr, "%s: inode %llu grown from %llu reads old bytes at +%zu (got %ld)\n", tag,
                            (unsigned long long)ino, (unsigned long long)old, bad_at, got);
                    ok = 0;
                }
                n_grown++;
            }
        }
        c2w_iput(r.w, ip);
    }
    if (vunmount(&r)) ok = 0;
    if (!clean_check(&r.dev, tag, 0)) ok = 0;
    dev_close(&r.dev);
    return ok;
}

static void test_crash(const char *image, int seqs, int ops) {
    uint64_t nb;
    uint8_t *base = load_image(image, &nb);
    crash_img = malloc(nb * BS);
    int bad_seqs = 0, recovered = 0, py_left = 24;
    for (int s = 0; s < seqs; s++) {
        struct vol v;
        memset(&v, 0, sizeof v);
        dev_open(&v.dev, base, nb, 1);
        v.nbuf = 256;
        v.env = (struct c2w_env){ &v, t_alloc, t_free, t_now, on_commit };
        fold_vol = 0;
        enospc_ok = 1;
        model_reset(&v);
        crash_vol = &v;
        CHECK(vmount(&v, 0) == 0);
        dg_mount = digest(c2w_fs(v.w));
        struct c2w_stats st0;
        c2w_stats(v.w, &st0);
        base_commits = st0.commits;                      /* the mount's own commit made dg_mount durable */
        ncommit_started = 0;
        v.dev.before_write = before_write;
        for (int k = 0; k < 3; k++) {
            crash_armed = 40, crash_taken = 0;
            for (int i = 0; i < ops && !crash_taken; i++) random_op(&v, 1);
            if (!crash_taken) {
                /* No write chose to crash: crash now (everything after the last flush may go). */
                crash_armed = 1;
                TCHECK(c2w_sync(v.w) == 0);
                if (!crash_taken) {
                    struct c2w_stats st;
                    c2w_stats(v.w, &st);
                    cd_crash_subset(&v.dev.cd, crash_img, 0);
                    crash_lo = (int)(st.commits - base_commits) - 1;
                    crash_hi = ncommit_started - 1;
                    crash_taken = 1;
                }
            }
            crash_armed = 0;
            char tag[64];
            snprintf(tag, sizeof tag, "crash-%d-%d", s, k);
            int py = py_left > 0 && (s * 3 + k) % (seqs * 3 / 24 + 1) == 0;
            if (!recover(crash_img, nb, py, tag)) bad_seqs++;
            else recovered++;
            py_left -= py;
        }
        v.dev.before_write = 0;
        release_all(&v);
        if (!c2w_readonly(v.w)) CHECK(vunmount(&v) == 0);
        else vunmount(&v);
        dev_close(&v.dev);
        mfree_all();
        if (bad_seqs > 5) break;
    }
    CHECK(bad_seqs == 0);
    printf("  %s: %d crash images recovered to a committed tree (%d replayed a journal, %d finished orphans, "
           "%d also checked by tools/c2fs.py)\n", image, recovered, n_replayed, n_orphans, n_py);
    CHECK(n_replayed > recovered / 4 && n_orphans > 0 && n_py > 0);
    free(crash_img);
    free(base);
}


/* ---- D5 review: hostile leaves, the writer on damaged volumes, allocation
 * failures, a write cut short then grown ---- */
static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }   /* the host is little-endian (as the format) */
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static int fill_in(void *c, uint64_t at, void *dst, size_t n) {
    (void)at;
    memset(dst, (int)(uintptr_t)c, n);
    return 0;
}
static int fail_in(void *c, uint64_t at, void *dst, size_t n) {   /* fails from byte (uintptr_t)c on */
    if (at + n > (uint64_t)(uintptr_t)c) return C2O_EFAULT;
    memset(dst, 0x77, n);
    return 0;
}
static struct vol *fresh_vol(struct vol *v, const char *image) {
    uint64_t nb;
    uint8_t *img = load_image(image, &nb);
    memset(v, 0, sizeof *v);
    dev_open(&v->dev, img, nb, 0);
    free(img);
    v->nbuf = 256;
    v->env = (struct c2w_env){ 0, t_alloc, t_free, t_now, 0 };
    return v;
}
static int child(struct c2w *w, struct c2ino *d, const char *name, struct c2ino **out) {
    uint64_t ino;
    uint16_t type;
    int r = c2fs_lookup(c2w_fs(w), &d->in, name, strlen(name), &ino, &type);
    return r ? r : c2w_iget(w, ino, out);
}

/* A leaf whose records overlap (8 bytes apart, 400 of them, keys
 * increasing, a good checksum): refused, and the writer never overruns. */
static void test_hostile_leaf(void) {
    struct vol v;
    fresh_vol(&v, "rw512.img");
    CHECK(vmount(&v, 0) == 0);
    struct c2ino *root, *x;
    struct c2w_new nw = { C2O_T_FILE, 0644, 0, 0, 0, 0 };
    CHECK(c2w_iget(v.w, C2FS_ROOT, &root) == 0);
    CHECK(c2w_create(v.w, root, "a", 1, &nw, &x) == 0);
    c2w_iput(v.w, x);
    uint64_t leaf;
    memcpy(&leaf, root->in.area, 8);
    struct bbuf *b;
    CHECK(bc_get(&v.cache.c, leaf, 1, &b) == 0);
    uint8_t *d = b->data;
    unsigned cnt = 400, start = 40 + 2 * cnt;
    memset(d + 26, 0, BS - 26);
    put16(d + 26, (uint16_t)cnt), put16(d + 28, (uint16_t)start), put64(d + 32, 0);
    for (unsigned i = 0; start + 8 * i + 8 <= BS; i++) {
        uint8_t *wd = d + start + 8 * i;
        put32(wd, i + 1), put16(wd + 4, C2O_T_FILE), put16(wd + 6, 1);
    }
    for (unsigned i = 0; i < cnt; i++) put16(d + 40 + 2 * i, (uint16_t)(start + 8 * i));
    put32(d + 4, c2fs_crc(c2w_fs(v.w)->seed, leaf, d, BS, 4));
    bc_dirty(&v.cache.c, b);
    bc_put(&v.cache.c, b);
    CHECK(c2w_create(v.w, root, "b", 1, &nw, &x) == C2O_EIO);
    CHECK(c2w_remove(v.w, root, "a", 1) < 0);
    c2w_iput(v.w, root);
    c2w_abandon(v.w);
    cache_close(&v.cache);
    dev_close(&v.dev);
}

/* Directory nodes damaged (and sealed again, mostly), then the writer used
 * on them: errors, never a crash or an overrun (ASan). */
static void test_writer_fuzz(int rounds) {
    struct vol v;
    fresh_vol(&v, "rw512.img");
    CHECK(vmount(&v, 0) == 0);
    struct c2ino *root, *dd, *x;
    struct c2w_new nw = { C2O_T_FILE, 0644, 0, 0, 0, 0 }, nd = { C2O_T_DIR, 0755, 0, 0, 0, 0 };
    CHECK(c2w_iget(v.w, C2FS_ROOT, &root) == 0);
    CHECK(c2w_create(v.w, root, "d", 1, &nd, &dd) == 0);
    char name[64];
    for (int i = 0; i < 400; i++) {
        snprintf(name, sizeof name, "file-with-a-longish-name-%03d", i);
        if (c2w_create(v.w, i % 3 ? dd : root, name, strlen(name), &nw, &x) == 0) {
            c2w_write(v.w, x, 0, (size_t)(i % 7) * 1000, fill_in, (void *)(uintptr_t)i);
            c2w_iput(v.w, x);
        }
    }
    uint32_t seed = c2w_fs(v.w)->seed;
    c2w_iput(v.w, dd);
    c2w_iput(v.w, root);
    CHECK(vunmount(&v) == 0);
    uint64_t nb = v.dev.nblocks, nodes[512];
    int nn = 0;
    uint8_t *base = malloc(nb * BS);
    memcpy(base, v.dev.flat, nb * BS);
    for (uint64_t blk = 0; blk < nb && nn < 512; blk++) {
        uint32_t m;
        memcpy(&m, base + blk * BS, 4);
        if (m == 0x4E524944u) nodes[nn++] = blk;             /* "DIRN" */
    }
    CHECK(nn >= 3);
    int mounted = 0, refused = 0;
    for (int it = 0; it < rounds && nn; it++) {
        memcpy(v.dev.flat, base, nb * BS);
        uint64_t blk = nodes[below((uint64_t)nn)];
        uint8_t *d = v.dev.flat + blk * BS;
        for (int k = 1 + (int)below(4); k > 0; k--) {
            size_t at = below(3) ? 8 + below(56) : 8 + below(BS - 8);   /* the header more often */
            d[at] = below(2) ? (uint8_t)rnd() : (uint8_t)(d[at] ^ (1u << below(8)));
        }
        if (below(4)) put32(d + 4, c2fs_crc(seed, blk, d, BS, 4));
        if (vmount(&v, 0)) {
            refused++;
            continue;
        }
        mounted++;
        if (c2w_iget(v.w, C2FS_ROOT, &root) == 0) {
            for (int k = 0; k < 12; k++) {
                struct c2ino *dir = root, *sub = 0;
                if (below(2) && child(v.w, root, "d", &sub) == 0 && sub->in.type == C2O_T_DIR) dir = sub;
                snprintf(name, sizeof name, "file-with-a-longish-name-%03d", (int)below(400));
                switch (below(4)) {
                case 0:
                    snprintf(name, sizeof name, "new-%d", k);
                    if (c2w_create(v.w, dir, name, strlen(name), &nw, &x) == 0) c2w_iput(v.w, x);
                    break;
                case 1: c2w_remove(v.w, dir, name, strlen(name)); break;
                case 2: c2w_rename(v.w, dir, name, strlen(name), root, "moved", 5, 0); break;
                default: {
                    struct c2fs_cursor cur;
                    memset(&cur, 0, sizeof cur);
                    char nm[C2FS_NAME_MAX + 1];
                    uint16_t nl, t;
                    uint64_t ino;
                    for (int j = 0; j < 500 && c2fs_next(c2w_fs(v.w), &dir->in, &cur, nm, &nl, &ino, &t) == 1; j++) {}
                }
                }
                if (sub) c2w_iput(v.w, sub);
            }
            c2w_iput(v.w, root);
        }
        c2w_abandon(v.w);
        cache_close(&v.cache);
    }
    printf("  writer fuzz: %d damaged volumes (%d mounted and changed, %d refused)\n", rounds, mounted, refused);
    free(base);
    dev_close(&v.dev);
}

/* Allocations fail now and then: an operation either fails with nothing
 * changed, or turns the volume read-only; the disk always checks clean. */
static void test_enomem(int rounds) {
    struct vol v;
    fresh_vol(&v, "rw512.img");
    int ro_rounds = 0, enomem = 0;
    struct c2w_new nw = { C2O_T_FILE, 0644, 0, 0, 0, 0 }, nd = { C2O_T_DIR, 0755, 0, 0, 0, 0 };
    char a[16], b[16];
    for (int round = 0; round < rounds; round++) {
        CHECK(vmount(&v, 0) == 0);
        struct c2ino *root, *dirs[4], *x;
        CHECK(c2w_iget(v.w, C2FS_ROOT, &root) == 0);
        for (int k = 0; k < 4; k++) {
            snprintf(a, sizeof a, "d%d", k);
            if (child(v.w, root, a, &dirs[k])) CHECK(c2w_create(v.w, root, a, 2, &nd, &dirs[k]) == 0);
        }
        fail_every = 25;
        for (int i = 0; i < 300 && !c2w_readonly(v.w); i++) {
            struct c2ino *d1 = dirs[below(4)], *d2 = dirs[below(4)];
            snprintf(a, sizeof a, "f%d", (int)below(60));
            snprintf(b, sizeof b, "f%d", (int)below(60));
            int r = 0;
            switch (below(6)) {
            case 0:
                if (!(r = c2w_create(v.w, d1, a, strlen(a), &nw, &x))) {
                    long w = c2w_write(v.w, x, 0, below(40000), fill_in, (void *)(uintptr_t)i);
                    if (w < 0) r = (int)w;
                    c2w_iput(v.w, x);
                }
                break;
            case 1: r = c2w_remove(v.w, d1, a, strlen(a)); break;
            case 2: r = c2w_rename(v.w, d1, a, strlen(a), d2, b, strlen(b), 0); break;
            case 3:
                if (!(r = child(v.w, d1, a, &x))) {
                    if (x->in.type == C2O_T_FILE) r = c2w_link(v.w, d2, b, strlen(b), x);
                    c2w_iput(v.w, x);
                }
                break;
            case 4:
                if (!(r = child(v.w, d1, a, &x))) {
                    if (x->in.type == C2O_T_FILE) r = c2w_truncate(v.w, x, below(60000));
                    c2w_iput(v.w, x);
                }
                break;
            default:
                if (!(r = child(v.w, d1, a, &x))) {
                    if (x->in.type == C2O_T_FILE) {
                        long w = c2w_write(v.w, x, below(50000), below(30000), fill_in, (void *)(uintptr_t)i);
                        if (w < 0) r = (int)w;
                    }
                    c2w_iput(v.w, x);
                }
            }
            enomem += r == C2O_ENOMEM;
        }
        fail_every = 0;
        for (int k = 0; k < 4; k++) c2w_iput(v.w, dirs[k]);
        c2w_iput(v.w, root);
        if (c2w_readonly(v.w)) {                   /* nothing more reaches the disk: as after a crash */
            CHECK(c2w_failed(v.w) && c2w_fsync(v.w) == C2O_EIO);   /* fsync never says yes after a failure */
            ro_rounds++;
            c2w_abandon(v.w);
            v.w = 0;
            cache_close(&v.cache);
            CHECK(vmount(&v, 0) == 0);               /* replay, orphans */
            CHECK(!c2w_readonly(v.w));
        }
        CHECK(c2w_fsync(v.w) == 0);
        CHECK(vunmount(&v) == 0);
        char tag[32];
        snprintf(tag, sizeof tag, "enomem round %d", round);
        CHECK(clean_check(&v.dev, tag, 0));
    }
    printf("  allocation failures: %d rounds, %llu failed allocations, %d ENOMEM results, %d rounds read-only\n",
           rounds, (unsigned long long)fails_given, enomem, ro_rounds);
    CHECK(enomem > 0 && ro_rounds > 0);
    dev_close(&v.dev);
}

/* A write whose copy fails partway leaves blocks mapped past the size;
 * growing the file later must show zeros there, not old bytes. */
static void test_grow_after_short_write(void) {
    struct vol v;
    fresh_vol(&v, "rw512.img");
    CHECK(vmount(&v, 0) == 0);
    struct c2ino *root, *x;
    struct c2w_new nw = { C2O_T_FILE, 0644, 0, 0, 0, 0 };
    CHECK(c2w_iget(v.w, C2FS_ROOT, &root) == 0);
    /* Old bytes everywhere free: a big file of 0xAB, removed, checkpointed. */
    CHECK(c2w_create(v.w, root, "old", 3, &nw, &x) == 0);
    CHECK(c2w_write(v.w, x, 0, 600000, fill_in, (void *)(uintptr_t)0xAB) == 600000);
    c2w_iput(v.w, x);
    CHECK(c2w_remove(v.w, root, "old", 3) == 0);
    CHECK(c2w_checkpoint(v.w) == 0);
    CHECK(c2w_create(v.w, root, "f", 1, &nw, &x) == 0);
    long w = c2w_write(v.w, x, 0, 300000, fail_in, (void *)(uintptr_t)10000);
    CHECK(w > 0 && w < 300000);
    uint64_t old = x->in.size;
    CHECK(c2w_truncate(v.w, x, 400000) == 0);
    static uint8_t buf[400000];
    CHECK(c2fs_read(c2w_fs(v.w), &x->in, 0, sizeof buf, copy_out, buf) == (long)sizeof buf);
    int zero = 1;
    for (uint64_t i = old; i < sizeof buf && zero; i++) zero = !buf[i];
    CHECK(zero);
    c2w_iput(v.w, x);
    c2w_iput(v.w, root);
    /* Shut down (power-off): read-only, but nothing lost, so fsync says yes. */
    CHECK(c2w_shutdown(v.w) == 0);
    CHECK(c2w_readonly(v.w) && !c2w_failed(v.w) && c2w_fsync(v.w) == 0);
    c2w_abandon(v.w);
    v.w = 0;
    cache_close(&v.cache);
    CHECK(clean_check(&v.dev, "grow after a short write", 0));
    dev_close(&v.dev);
}

/* "fsck IMG": the C checker over an image file (test_c2fs_tool.py plants
 * problems and asks both checkers): its messages, exit 0 when clean. */
static int fsck_file(char *path) {
    char *slash = strrchr(path, '/');
    if (slash) *slash = 0, DIR_ = path, path = slash + 1;
    else DIR_ = ".";
    uint64_t nb;
    uint8_t *img = load_image(path, &nb);
    struct dev d;
    dev_open(&d, img, nb, 0);
    struct cache k;
    cache_open(&k, &d, 64);
    struct c2fs fs;
    int r = c2fs_open(&fs, (struct c2fs_io){ &k.c, io_get, io_put }, nb), p = 1;
    if (r) printf("c2fs_open: %d\n", r);
    else {
        static char msgs[16384];
        p = c2fs_fsck(&fs, f_alloc, free, msgs, sizeof msgs);
        fputs(msgs, stdout);
    }
    cache_close(&k);
    dev_close(&d);
    free(img);
    return p ? 1 : 0;
}

/* A listing's view of an inode (c2w_peek): what the held one says, with no
 * reference taken; free and damaged inodes are errors that change nothing. */
static void test_peek(void) {
    struct vol v;
    fresh_vol(&v, "rw512.img");
    CHECK(vmount(&v, 0) == 0);
    struct c2ino *root, *x;
    struct c2w_new nw = { C2O_T_FILE, 0644, 0, 0, 0, 0 };
    struct c2fs_inode in;
    CHECK(c2w_iget(v.w, C2FS_ROOT, &root) == 0);
    CHECK(c2w_create(v.w, root, "peek", 4, &nw, &x) == 0);
    uint64_t ino = x->in.ino;
    CHECK(c2w_peek(v.w, ino, &in) == 0 && in.size == 0 && x->refs == 1);
    x->in.size = 123;                                        /* newer than the block: the held one wins */
    CHECK(c2w_peek(v.w, ino, &in) == 0 && in.size == 123 && x->refs == 1);
    x->in.size = 0;
    c2w_iput(v.w, x);
    CHECK(c2w_peek(v.w, ino, &in) == 0 && in.ino == ino && in.size == 0);
    CHECK(c2w_peek(v.w, ino + 1, &in) == C2O_ENOENT);
    CHECK(!c2w_readonly(v.w));
    c2w_iput(v.w, root);
    CHECK(c2w_unmount(v.w) == 0);
    cache_close(&v.cache);
    dev_close(&v.dev);
    mfree_all();
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "fsck")) return fsck_file(argv[2]);
    DIR_ = argc > 1 ? argv[1] : "build/host/c2fs";
    int quick = argc > 2 && !strcmp(argv[2], "quick");
    debug_each = getenv("C2FS_DEBUG") != 0;
    test_random("rw512.img", 0, quick ? 3000 : 20000, 256, 1);
    test_random("rwfold.img", 1, quick ? 3000 : 20000, 512, 1);
    test_random("rwbig.img", 0, quick ? 3000 : 30000, 1024, 0);
    test_crash("rw512.img", quick ? 100 : 1000, 40);
    printf("  %llu recovered files grown, zeros past their old sizes\n", (unsigned long long)n_grown);
    CHECK(n_grown > 0);
    test_hostile_leaf();
    test_writer_fuzz(quick ? 300 : 3000);
    test_enomem(quick ? 20 : 150);
    test_grow_after_short_write();
    test_peek();
    CHECK(bugs == 0);
    CHECK_DONE("test_c2fs_rw");
}
