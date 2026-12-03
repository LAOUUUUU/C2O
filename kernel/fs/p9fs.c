/* The host's folder through 9P2000.L (disk lane D7, decision 027,
 * docs/modules/host-folder.md). Every vnode holds a fid walked to its
 * file; files open a reading and a writing fid when first needed;
 * directories open one for listing. Nothing is cached: sizes, times and
 * listings come from the host each time, so changes made on the Mac show
 * at once. Metadata calls run under the VFS lock (they wait for the host,
 * so the rest of the VFS waits too: fine for a shared folder); file
 * reads and writes run without it (VOPS_UNLOCKED_IO | VOPS_POSITIONED).
 * Messages are built and checked by p9_msg.c. Our own code. */
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "p9.h"
#include "pmm.h"
#include "vfs.h"
#include "vm.h"

#define VERSION "9P2000.L"
#define RD_COUNT 8192                     /* bytes of directory entries per Treaddir */

struct p9fs {
    struct p9_link *l;
    uint32_t msize;
    uint32_t next_fid;                    /* atomic */
};

struct p9node {
    struct vnode v;                       /* first */
    struct p9fs *fs;
    uint32_t fid;                         /* walked to the file, never opened */
    uint32_t rfid, wfid, dfid;            /* opened for reading / writing / listing, or NOFID */
    uint32_t iounit;                      /* of the open fids (0: msize decides) */
    struct kmutex lock;                   /* the opened fids, the listing cursor */
    uint8_t *rd_buf;                      /* the last Treaddir answer */
    uint32_t rd_len, rd_pos;
    uint64_t rd_index, rd_cookie;
    uint64_t rd_asked;                    /* the cookie of the last Treaddir in this pass */
    int rd_eof, rd_any;                   /* rd_any: a Treaddir was sent in this pass */
};

static struct p9node *N(struct vnode *v) { return (struct p9node *)v; }

static uint32_t new_fid(struct p9fs *fs) {
    for (;;) {
        uint32_t f = __atomic_fetch_add(&fs->next_fid, 1, __ATOMIC_RELAXED);
        if (f != P9_NOFID && f != 0) return f;   /* 0 is the root's */
    }
}

/* One request and its answer: build fills the T buffer and returns its
 * length; check reads the answer. Both get the slot. */
#define RPC(fs, s, err, BUILD, CHECK)                                     \
    do {                                                                  \
        struct p9_slot *s = p9_slot_get((fs)->l);                         \
        if (!s) { err = C2O_EIO; break; }                                 \
        uint32_t tlen_ = (BUILD), rlen_ = 0;                              \
        err = tlen_ ? p9_call((fs)->l, s, tlen_, &rlen_) : C2O_ENAMETOOLONG; \
        if (!err) err = (CHECK);                                          \
        p9_slot_put((fs)->l, s);                                          \
    } while (0)

static void clunk(struct p9fs *fs, uint32_t fid) {
    if (fid == P9_NOFID) return;
    int e;
    RPC(fs, s, e, p9_tclunk(s->t, s->cap, s->tag, fid), p9_rcheck(s->r, rlen_, P9_TCLUNK, s->tag));
    (void)e;                              /* the fid is gone either way */
}

/* Walk from dfid to name (or clone dfid, len 0) into a new fid: 0 and *fid, *q. */
static int walk(struct p9fs *fs, uint32_t dfid, const char *name, size_t len, uint32_t *fid, struct p9_qid *q) {
    uint32_t nf = new_fid(fs);
    uint16_t l16 = (uint16_t)len;
    struct p9_qid qs[P9_MAXWELEM];
    uint16_t n = 0;
    int e;
    RPC(fs, s, e, p9_twalk(s->t, s->cap, s->tag, dfid, nf, len ? 1 : 0, &name, &l16),
        p9_rwalk(s->r, rlen_, s->tag, &n, qs));
    if (e) return e;
    if (n > (len ? 1 : 0)) {                     /* more than asked: the host is confused */
        clunk(fs, nf);
        return C2O_EIO;
    }
    if (n != (len ? 1 : 0)) return C2O_ENOENT;   /* a partial walk makes no fid */
    *fid = nf;
    if (q && len) *q = qs[0];
    return 0;
}

static int getattr(struct p9fs *fs, uint32_t fid, struct p9_attr *a) {
    int e;
    RPC(fs, s, e, p9_tgetattr(s->t, s->cap, s->tag, fid, P9_GETATTR_BASIC | P9_GETATTR_BTIME),
        p9_rgetattr(s->r, rlen_, s->tag, a));
    return e;
}

static const struct vnode_ops file_ops, other_ops;

static int type_of(const struct p9_qid *q) {
    return q->type & P9_QTDIR ? C2O_T_DIR : q->type & P9_QTSYMLINK ? C2O_T_LINK : C2O_T_FILE;
}

/* A node for fid (its reference for the caller), or 0 (fid clunked). */
static struct vnode *node_new(struct p9fs *fs, uint32_t fid, int type) {
    struct p9node *n = kmalloc(sizeof *n);
    if (!n) {
        clunk(fs, fid);
        return 0;
    }
    memset(n, 0, sizeof *n);
    n->v.ops = type == C2O_T_FILE ? &file_ops : &other_ops;
    n->v.refs = 1;
    n->v.type = type;
    n->fs = fs;
    n->fid = fid;
    n->rfid = n->wfid = n->dfid = P9_NOFID;
    n->lock = (struct kmutex)KMUTEX_INIT("p9node");
    return &n->v;
}

/* The fid opened for mode (P9_O_RDONLY/WRONLY; listing: RDONLY on a
 * directory), opened on first use. 0 and *fid, or an error. */
static int opened(struct p9node *n, uint32_t mode, uint32_t *slot, uint32_t *fid) {
    kmutex_lock(&n->lock);
    int e = 0;
    if (*slot == P9_NOFID) {
        uint32_t f;
        e = walk(n->fs, n->fid, 0, 0, &f, 0);
        if (!e) {
            struct p9_qid q;
            uint32_t io = 0;
            RPC(n->fs, s, e, p9_tlopen(s->t, s->cap, s->tag, f, mode), p9_ropen(s->r, rlen_, P9_TLOPEN, s->tag, &q, &io));
            if (e) {
                clunk(n->fs, f);
            } else {
                *slot = f;
                if (io && (!n->iounit || io < n->iounit)) n->iounit = io;
            }
        }
    }
    *fid = *slot;
    kmutex_unlock(&n->lock);
    return e;
}

/* ---- directories ---- */
static int p_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    struct p9node *d = N(dir);
    uint32_t f;
    struct p9_qid q;
    int e = walk(d->fs, d->fid, name, len, &f, &q);
    if (e) return e;
    *out = node_new(d->fs, f, type_of(&q));
    return *out ? 0 : C2O_ENOMEM;
}

static int p_create(struct vnode *dir, const char *name, size_t len, const struct vnode_new *nw, struct vnode **out) {
    struct p9node *d = N(dir);
    struct p9fs *fs = d->fs;
    uint16_t l16 = (uint16_t)len;
    uint32_t mode = nw->mode & 07777, open_fid = P9_NOFID;
    int e;
    if (nw->type == C2O_T_FILE) {
        /* Tlcreate turns a clone of the directory's fid into the new file, open. */
        if ((e = walk(fs, d->fid, 0, 0, &open_fid, 0))) return e;
        struct p9_qid q;
        uint32_t io = 0;
        RPC(fs, s, e, p9_tlcreate(s->t, s->cap, s->tag, open_fid, name, l16, P9_O_RDWR | P9_O_CREAT | P9_O_EXCL, mode, nw->gid),
            p9_ropen(s->r, rlen_, P9_TLCREATE, s->tag, &q, &io));
        if (e) {
            clunk(fs, open_fid);
            return e;
        }
    } else if (nw->type == C2O_T_DIR) {
        struct p9_qid q;
        RPC(fs, s, e, p9_tmkdir(s->t, s->cap, s->tag, d->fid, name, l16, mode, nw->gid),
            p9_rqid(s->r, rlen_, P9_TMKDIR, s->tag, &q));
        if (e) return e;
    } else if (nw->type == C2O_T_LINK) {
        if (nw->target_len > 0xffff) return C2O_ENAMETOOLONG;
        struct p9_qid q;
        RPC(fs, s, e,
            p9_tsymlink(s->t, s->cap, s->tag, d->fid, name, l16, nw->target, (uint16_t)nw->target_len, nw->gid),
            p9_rqid(s->r, rlen_, P9_TSYMLINK, s->tag, &q));
        if (e) return e;
    } else {
        return C2O_EINVAL;
    }
    uint32_t f;
    struct p9_qid q;
    if ((e = walk(fs, d->fid, name, len, &f, &q))) {
        /* Made but not reachable: take it away again, so a failed create
         * leaves nothing behind (best effort). */
        clunk(fs, open_fid);
        int u;
        RPC(fs, s, u, p9_tunlinkat(s->t, s->cap, s->tag, d->fid, name, l16, nw->type == C2O_T_DIR ? P9_AT_REMOVEDIR : 0),
            p9_rcheck(s->r, rlen_, P9_TUNLINKAT, s->tag));
        (void)u;
        return e;
    }
    struct vnode *v = node_new(fs, f, type_of(&q));
    if (!v) {
        clunk(fs, open_fid);
        return C2O_ENOMEM;
    }
    if (open_fid != P9_NOFID) N(v)->rfid = N(v)->wfid = open_fid;   /* open for both: released once */
    *out = v;
    return 0;
}

static int p_remove(struct vnode *dir, const char *name, size_t len) {
    struct p9node *d = N(dir);
    uint32_t f;
    struct p9_qid q;
    int e = walk(d->fs, d->fid, name, len, &f, &q);
    if (e) return e;
    clunk(d->fs, f);
    uint32_t flags = type_of(&q) == C2O_T_DIR ? P9_AT_REMOVEDIR : 0;
    RPC(d->fs, s, e, p9_tunlinkat(s->t, s->cap, s->tag, d->fid, name, (uint16_t)len, flags),
        p9_rcheck(s->r, rlen_, P9_TUNLINKAT, s->tag));
    return e;
}

static int p_rename(struct vnode *odir, const char *oname, size_t olen, struct vnode *ndir, const char *nname,
                    size_t nlen, unsigned flags) {
    struct p9node *o = N(odir), *n = N(ndir);
    int e;
    if (flags & ~(unsigned)C2O_RENAME_NOREPLACE) return C2O_EINVAL;
    if (flags & C2O_RENAME_NOREPLACE) {
        /* 9P has no "no replace": checked first (another client could
         * make the name in between). */
        uint32_t f;
        e = walk(n->fs, n->fid, nname, nlen, &f, 0);
        if (!e) {
            clunk(n->fs, f);
            return C2O_EEXIST;
        }
        if (e != C2O_ENOENT) return e;
    }
    RPC(o->fs, s, e,
        p9_trenameat(s->t, s->cap, s->tag, o->fid, oname, (uint16_t)olen, n->fid, nname, (uint16_t)nlen),
        p9_rcheck(s->r, rlen_, P9_TRENAMEAT, s->tag));
    return e;
}

/* The VFS asks entry by entry; the host answers in batches from a cookie.
 * The cursor follows one pass; any other index starts again from 0. */
static int p_readdir(struct vnode *dir, uint64_t index, struct c2o_dirent *out) {
    struct p9node *d = N(dir);
    uint32_t fid;
    int e = opened(d, P9_O_RDONLY, &d->dfid, &fid);
    if (e) return e;
    kmutex_lock(&d->lock);
    if (!d->rd_buf && !(d->rd_buf = kmalloc(RD_COUNT))) {
        kmutex_unlock(&d->lock);
        return C2O_ENOMEM;
    }
    if (index == 0 || index != d->rd_index) {
        d->rd_index = d->rd_cookie = 0;
        d->rd_len = d->rd_pos = 0;
        d->rd_eof = d->rd_any = 0;
    }
    uint32_t count = d->fs->msize - P9_RREAD_HDR < RD_COUNT ? d->fs->msize - P9_RREAD_HDR : RD_COUNT;
    int r = 0;
    for (;;) {
        if (d->rd_pos == d->rd_len) {
            if (d->rd_eof) break;
            if (d->rd_any && d->rd_cookie == d->rd_asked) {   /* no progress: the host repeats itself */
                r = C2O_EIO;
                break;
            }
            d->rd_any = 1;
            d->rd_asked = d->rd_cookie;
            const uint8_t *data;
            uint32_t cnt = 0;
            RPC(d->fs, s, e, p9_treaddir(s->t, s->cap, s->tag, fid, d->rd_cookie, count), ({
                    int c = p9_rdata(s->r, rlen_, P9_TREADDIR, s->tag, count, &data, &cnt);
                    if (!c) memcpy(d->rd_buf, data, cnt);   /* the slot goes back before we parse */
                    c;
                }));
            if (e) {
                r = e;
                break;
            }
            d->rd_len = cnt;
            d->rd_pos = 0;
            if (!cnt) {
                d->rd_eof = 1;
                break;
            }
        }
        struct p9_dirent en;
        int g = p9_dirent_next(d->rd_buf, d->rd_len, &d->rd_pos, &en);
        if (g < 0) {
            r = g;
            break;
        }
        d->rd_cookie = en.offset;
        if ((en.name_len == 1 && en.name[0] == '.') || (en.name_len == 2 && en.name[0] == '.' && en.name[1] == '.'))
            continue;
        if (en.name_len > C2O_NAME_MAX) continue;   /* a host name we can't show */
        if (d->rd_index++ == index) {
            out->type = (uint32_t)type_of(&en.qid);
            out->name_len = en.name_len;
            out->size = 0;
            memcpy(out->name, en.name, en.name_len);
            out->name[en.name_len] = 0;
            r = 1;
            break;
        }
    }
    if (d->rd_eof) {                      /* a pass ended: the batch buffer goes back */
        kfree(d->rd_buf);
        d->rd_buf = 0;
    }
    kmutex_unlock(&d->lock);
    return r;
}

/* ---- files: without the VFS lock ---- */
static uint32_t chunk(struct p9node *n, uint32_t hdr) {
    uint32_t m = n->fs->msize - hdr;
    return n->iounit && n->iounit < m ? n->iounit : m;
}

/* User memory may fault, and a fault on a mapping of a /host file asks
 * this file system for pages: never copy to or from it while holding a
 * request slot. Kernel buffers (what the system calls pass today) are
 * copied straight in and out of the slot; user ones go through a bounce
 * buffer of the largest piece. */
#define BOUNCE_ORDER 4                    /* 64 KiB: the largest message */
static uint8_t *bounce_get(const struct iobuf *io) {
    if (!io->pt) return 0;
    uint64_t pa = pmm_alloc(BOUNCE_ORDER);
    return pa ? (uint8_t *)(uintptr_t)phys_to_virt(pa) : (uint8_t *)-1;
}
static void bounce_put(uint8_t *b) {
    if (b && b != (uint8_t *)-1) pmm_free(virt_to_phys((uint64_t)(uintptr_t)b), BOUNCE_ORDER);
}

static long p_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t len) {
    struct p9node *n = N(v);
    uint32_t fid;
    int e = opened(n, P9_O_RDONLY, &n->rfid, &fid);
    if (e) return e;
    uint8_t *bb = bounce_get(io);
    if (bb == (uint8_t *)-1) return C2O_ENOMEM;
    uint64_t done = 0;
    while (done < len) {
        uint32_t ask = len - done < chunk(n, P9_RREAD_HDR) ? (uint32_t)(len - done) : chunk(n, P9_RREAD_HDR);
        uint32_t cnt = 0;
        RPC(n->fs, s, e, p9_tread(s->t, s->cap, s->tag, fid, off + done, ask), ({
                const uint8_t *data;
                int c = p9_rdata(s->r, rlen_, P9_TREAD, s->tag, ask, &data, &cnt);
                if (!c && cnt) {
                    if (bb) memcpy(bb, data, cnt);
                    else if (io_out(io, done, data, cnt)) c = C2O_EFAULT;
                }
                c;
            }));
        if (!e && bb && cnt && io_out(io, done, bb, cnt)) e = C2O_EFAULT;
        if (e) break;
        done += cnt;
        if (cnt < ask) break;                       /* the end of the file */
    }
    bounce_put(bb);
    return done ? (long)done : e;
}

static long p_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t len) {
    struct p9node *n = N(v);
    uint32_t fid;
    int e = opened(n, P9_O_WRONLY, &n->wfid, &fid);
    if (e) return e;
    uint8_t *bb = bounce_get(io);
    if (bb == (uint8_t *)-1) return C2O_ENOMEM;
    uint64_t done = 0;
    while (done < len) {
        uint32_t ask = len - done < chunk(n, P9_TWRITE_HDR) ? (uint32_t)(len - done) : chunk(n, P9_TWRITE_HDR);
        uint32_t cnt = 0;
        int fault = 0;
        if (bb && io_in(io, done, bb, ask)) {
            e = C2O_EFAULT;
            break;
        }
        RPC(n->fs, s, e, ({
                uint32_t t = p9_twrite(s->t, s->cap, s->tag, fid, off + done, ask);
                if (t && bb) memcpy(s->t + P9_TWRITE_HDR, bb, ask);
                else if (t && io_in(io, done, s->t + P9_TWRITE_HDR, ask)) t = 0, fault = 1;
                t;
            }),
            p9_rwrite(s->r, rlen_, s->tag, ask, &cnt));
        if (fault) e = C2O_EFAULT;
        if (!e && !cnt) e = C2O_EIO;                /* the host took nothing: don't let callers spin */
        if (e) break;
        done += cnt;
        if (cnt < ask) break;
    }
    bounce_put(bb);
    return done ? (long)done : e;
}

static int p_truncate(struct vnode *v, uint64_t size) {
    struct p9node *n = N(v);
    struct p9_setattr a = { .valid = P9_SETATTR_SIZE, .size = size };
    int e;
    RPC(n->fs, s, e, p9_tsetattr(s->t, s->cap, s->tag, n->fid, &a), p9_rcheck(s->r, rlen_, P9_TSETATTR, s->tag));
    return e;
}

/* ---- metadata ---- */
/* Host times as ns, clamped where a made-up value wouldn't fit. */
static int64_t ns(uint64_t sec, uint64_t nsec) {
    if (sec >= 9223372035ull) return INT64_MAX;
    return (int64_t)sec * 1000000000ll + (int64_t)(nsec % 1000000000ull);
}

static void p_statx(struct vnode *v, struct c2o_statx *st) {
    struct p9node *n = N(v);
    struct p9_attr a;
    if (getattr(n->fs, n->fid, &a)) {
        st->type = (uint32_t)v->type;          /* the host didn't answer: what we know */
        return;
    }
    uint32_t fmt = a.mode & P9_S_IFMT;
    st->type = fmt == P9_S_IFDIR ? C2O_T_DIR : fmt == P9_S_IFLNK ? C2O_T_LINK : (uint32_t)v->type;
    st->mode = a.mode & 07777;
    st->uid = a.uid;
    st->gid = a.gid;
    st->nlink = (uint32_t)a.nlink;
    st->size = a.size;
    st->alloc = a.blocks * 512;
    st->ino = a.qid.path;
    st->atime_ns = ns(a.atime_sec, a.atime_nsec);
    st->mtime_ns = ns(a.mtime_sec, a.mtime_nsec);
    st->ctime_ns = ns(a.ctime_sec, a.ctime_nsec);
    st->btime_ns = (a.valid & P9_GETATTR_BTIME) ? ns(a.btime_sec, a.btime_nsec) : 0;
}

static void p_stat(struct vnode *v, struct c2o_stat *st) {
    struct c2o_statx x;
    memset(&x, 0, sizeof x);
    p_statx(v, &x);
    st->type = x.type;
    st->nlink = x.nlink;
    st->size = x.size;
    st->ino = x.ino;
}

/* Only regular files on the host open: a FIFO or a device there would
 * hold a request slot for as long as nobody wrote to it (C2O_EINVAL).
 * Asked by the VFS before an open file is handed out, without its lock. */
static int p_open(struct vnode *v, unsigned flags) {
    (void)flags;
    struct p9_attr a;
    int e = getattr(N(v)->fs, N(v)->fid, &a);
    if (!e && (a.mode & P9_S_IFMT) != P9_S_IFREG) e = C2O_EINVAL;
    return e;
}

static int p_size(struct vnode *v, uint64_t *out) {
    struct p9_attr a;
    int e = getattr(N(v)->fs, N(v)->fid, &a);
    if (!e) *out = a.size;
    return e;
}

static void split_ns(int64_t t, uint64_t *sec, uint64_t *nsec) {
    int64_t s = t / 1000000000ll, r = t % 1000000000ll;
    if (r < 0) s -= 1, r += 1000000000ll;
    *sec = (uint64_t)s;
    *nsec = (uint64_t)r;
}

static int p_setattr(struct vnode *v, const struct c2o_setattr *a) {
    struct p9node *n = N(v);
    struct p9_setattr p = { 0 };
    /* The host keeps no C2O attribute flags and no settable birth time:
     * flags other than none are refused, a birth time is ignored. */
    if ((a->mask & C2O_SET_FLAGS) && a->flags) return C2O_EINVAL;
    if (a->mask & C2O_SET_MODE) p.valid |= P9_SETATTR_MODE, p.mode = a->mode & 07777;
    if (a->mask & C2O_SET_UID) p.valid |= P9_SETATTR_UID, p.uid = a->uid;
    if (a->mask & C2O_SET_GID) p.valid |= P9_SETATTR_GID, p.gid = a->gid;
    if (a->mask & C2O_SET_ATIME_NOW) p.valid |= P9_SETATTR_ATIME;
    else if (a->mask & C2O_SET_ATIME) p.valid |= P9_SETATTR_ATIME | P9_SETATTR_ATIME_SET, split_ns(a->atime_ns, &p.atime_sec, &p.atime_nsec);
    if (a->mask & C2O_SET_MTIME_NOW) p.valid |= P9_SETATTR_MTIME;
    else if (a->mask & C2O_SET_MTIME) p.valid |= P9_SETATTR_MTIME | P9_SETATTR_MTIME_SET, split_ns(a->mtime_ns, &p.mtime_sec, &p.mtime_nsec);
    if (!p.valid) return 0;
    int e;
    RPC(n->fs, s, e, p9_tsetattr(s->t, s->cap, s->tag, n->fid, &p), p9_rcheck(s->r, rlen_, P9_TSETATTR, s->tag));
    return e;
}

static long p_readlink(struct vnode *v, char *buf, size_t cap) {
    struct p9node *n = N(v);
    long r = 0;
    int e;
    RPC(n->fs, s, e, p9_treadlink(s->t, s->cap, s->tag, n->fid), ({
            const char *t;
            uint16_t tl;
            int c = p9_rreadlink(s->r, rlen_, s->tag, &t, &tl);
            if (!c) {
                memcpy(buf, t, tl < cap ? tl : cap);
                r = tl;
            }
            c;
        }));
    return e ? e : r;
}

static void p_statfs(struct vnode *v, struct c2o_statfs *st) {
    struct p9node *n = N(v);
    struct p9_statfs f;
    int e;
    RPC(n->fs, s, e, p9_tstatfs(s->t, s->cap, s->tag, n->fid), p9_rstatfs(s->r, rlen_, s->tag, &f));
    st->kind = C2O_FSK_9P;
    st->name_max = C2O_NAME_MAX;
    if (e) return;
    st->block_size = f.bsize;
    st->total_bytes = f.blocks * f.bsize;
    st->free_bytes = f.bfree * f.bsize;
    st->avail_bytes = f.bavail * f.bsize;
    st->files = f.files >= f.ffree ? f.files - f.ffree : 0;
    if (f.namelen && f.namelen < st->name_max) st->name_max = f.namelen;
}

static void p_release(struct vnode *v) {
    struct p9node *n = N(v);
    if (n->wfid != n->rfid) clunk(n->fs, n->wfid);
    clunk(n->fs, n->rfid);
    clunk(n->fs, n->dfid);
    clunk(n->fs, n->fid);
    kfree(n->rd_buf);
    kfree(n);
}

static const struct vnode_ops file_ops = {
    .flags = VOPS_UNLOCKED_IO | VOPS_POSITIONED,
    .read = p_read, .write = p_write, .truncate = p_truncate, .stat = p_stat, .statx = p_statx,
    .setattr = p_setattr, .statfs = p_statfs, .release = p_release, .size = p_size, .open = p_open,
};

static const struct vnode_ops other_ops = {
    .lookup = p_lookup, .create = p_create, .remove = p_remove, .rename = p_rename, .readdir = p_readdir,
    .stat = p_stat, .statx = p_statx, .setattr = p_setattr, .readlink = p_readlink, .statfs = p_statfs,
    .release = p_release,
};

int p9fs_mount(struct p9_link *l, const char *path) {
    struct p9fs *fs = kmalloc(sizeof *fs);
    if (!fs) return C2O_ENOMEM;
    fs->l = l;
    fs->next_fid = 1;
    int e;
    uint32_t msize = 0;
    char ver[16];
    RPC(fs, s, e, p9_tversion(s->t, s->cap, p9_link_cap(l), VERSION), p9_rversion(s->r, rlen_, &msize, ver, sizeof ver));
    if (!e && (strcmp(ver, VERSION) || msize < 4096 || msize > p9_link_cap(l))) e = C2O_ENOSYS;
    if (e) {
        kfree(fs);
        return e;
    }
    fs->msize = msize;
    struct p9_qid q;
    RPC(fs, s, e, p9_tattach(s->t, s->cap, s->tag, 0, "c2o", "", 0), p9_rqid(s->r, rlen_, P9_TATTACH, s->tag, &q));
    if (e) {
        kfree(fs);
        return e;
    }
    struct vnode *root = node_new(fs, 0, C2O_T_DIR);
    if (!root) {
        kfree(fs);
        return C2O_ENOMEM;
    }
    e = vfs_mkdir("/", path, strlen(path));
    if (!e || e == C2O_EEXIST) e = vfs_mount(path, root);
    if (e) {
        p_release(root);                  /* clunks the root fid */
        kfree(fs);
    }
    return e;
}
