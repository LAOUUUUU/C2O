/* The 9P2000.L codec, pure (disk lane D7, decision 027). Layouts from
 * diod's protocol.md and the 9P2000 RFC draft; type numbers, errno and
 * flag values confirmed against QEMU's 9P server (see p9.h). Every field
 * read is bounds-checked against the length the device wrote; a reply
 * must be exactly as long as its size field and its type says. Host-tested
 * by tests/host/test_p9.c. Our own code. */
#include "p9.h"
#include "c2o_abi.h"

/* ---- writing ---- */
struct wr {
    uint8_t *b;
    uint32_t cap, n;
    int bad;
};

static void put(struct wr *w, uint64_t v, int bytes) {
    if (w->bad || w->cap - w->n < (uint32_t)bytes) {
        w->bad = 1;
        return;
    }
    for (int i = 0; i < bytes; i++) w->b[w->n++] = (uint8_t)(v >> (8 * i));
}

static void put_str(struct wr *w, const char *s, uint32_t len) {
    if (len > 0xffff) w->bad = 1;
    put(w, len, 2);
    if (w->bad || w->cap - w->n < len) {
        w->bad = 1;
        return;
    }
    for (uint32_t i = 0; i < len; i++) w->b[w->n++] = (uint8_t)s[i];
}

static uint32_t c_len(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

static struct wr begin(uint8_t *b, uint32_t cap, uint8_t type, uint16_t tag) {
    struct wr w = { b, cap, 0, 0 };
    put(&w, 0, 4);                 /* size, filled in by finish */
    put(&w, type, 1);
    put(&w, tag, 2);
    return w;
}

static uint32_t finish(struct wr *w, uint32_t extra) {
    if (w->bad) return 0;
    uint32_t n = w->n + extra;
    for (int i = 0; i < 4; i++) w->b[i] = (uint8_t)(n >> (8 * i));
    return n;
}

uint32_t p9_tversion(uint8_t *b, uint32_t cap, uint32_t msize, const char *version) {
    struct wr w = begin(b, cap, P9_TVERSION, P9_NOTAG);
    put(&w, msize, 4);
    put_str(&w, version, c_len(version));
    return finish(&w, 0);
}

uint32_t p9_tattach(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, const char *uname, const char *aname,
                    uint32_t n_uname) {
    struct wr w = begin(b, cap, P9_TATTACH, tag);
    put(&w, fid, 4);
    put(&w, P9_NOFID, 4);          /* afid: no authentication */
    put_str(&w, uname, c_len(uname));
    put_str(&w, aname, c_len(aname));
    put(&w, n_uname, 4);
    return finish(&w, 0);
}

uint32_t p9_twalk(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint32_t newfid, int n,
                  const char *const *names, const uint16_t *lens) {
    if (n < 0 || n > P9_MAXWELEM) return 0;
    struct wr w = begin(b, cap, P9_TWALK, tag);
    put(&w, fid, 4);
    put(&w, newfid, 4);
    put(&w, (uint32_t)n, 2);
    for (int i = 0; i < n; i++) put_str(&w, names[i], lens[i]);
    return finish(&w, 0);
}

static uint32_t fid_only(uint8_t *b, uint32_t cap, uint8_t type, uint16_t tag, uint32_t fid) {
    struct wr w = begin(b, cap, type, tag);
    put(&w, fid, 4);
    return finish(&w, 0);
}

uint32_t p9_tclunk(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid) { return fid_only(b, cap, P9_TCLUNK, tag, fid); }
uint32_t p9_treadlink(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid) {
    return fid_only(b, cap, P9_TREADLINK, tag, fid);
}
uint32_t p9_tstatfs(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid) { return fid_only(b, cap, P9_TSTATFS, tag, fid); }

uint32_t p9_tlopen(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint32_t flags) {
    struct wr w = begin(b, cap, P9_TLOPEN, tag);
    put(&w, fid, 4);
    put(&w, flags, 4);
    return finish(&w, 0);
}

uint32_t p9_tlcreate(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, const char *name, uint16_t nlen,
                     uint32_t flags, uint32_t mode, uint32_t gid) {
    struct wr w = begin(b, cap, P9_TLCREATE, tag);
    put(&w, fid, 4);
    put_str(&w, name, nlen);
    put(&w, flags, 4);
    put(&w, mode, 4);
    put(&w, gid, 4);
    return finish(&w, 0);
}

uint32_t p9_tmkdir(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t dfid, const char *name, uint16_t nlen,
                   uint32_t mode, uint32_t gid) {
    struct wr w = begin(b, cap, P9_TMKDIR, tag);
    put(&w, dfid, 4);
    put_str(&w, name, nlen);
    put(&w, mode, 4);
    put(&w, gid, 4);
    return finish(&w, 0);
}

uint32_t p9_tsymlink(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t dfid, const char *name, uint16_t nlen,
                     const char *target, uint16_t tlen, uint32_t gid) {
    struct wr w = begin(b, cap, P9_TSYMLINK, tag);
    put(&w, dfid, 4);
    put_str(&w, name, nlen);
    put_str(&w, target, tlen);
    put(&w, gid, 4);
    return finish(&w, 0);
}

uint32_t p9_tgetattr(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t mask) {
    struct wr w = begin(b, cap, P9_TGETATTR, tag);
    put(&w, fid, 4);
    put(&w, mask, 8);
    return finish(&w, 0);
}

uint32_t p9_tsetattr(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, const struct p9_setattr *a) {
    struct wr w = begin(b, cap, P9_TSETATTR, tag);
    put(&w, fid, 4);
    put(&w, a->valid, 4);
    put(&w, a->mode, 4);
    put(&w, a->uid, 4);
    put(&w, a->gid, 4);
    put(&w, a->size, 8);
    put(&w, a->atime_sec, 8);
    put(&w, a->atime_nsec, 8);
    put(&w, a->mtime_sec, 8);
    put(&w, a->mtime_nsec, 8);
    return finish(&w, 0);
}

static uint32_t fid_off_count(uint8_t *b, uint32_t cap, uint8_t type, uint16_t tag, uint32_t fid, uint64_t off,
                              uint32_t count) {
    struct wr w = begin(b, cap, type, tag);
    put(&w, fid, 4);
    put(&w, off, 8);
    put(&w, count, 4);
    return finish(&w, 0);
}

uint32_t p9_tread(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count) {
    return fid_off_count(b, cap, P9_TREAD, tag, fid, off, count);
}
uint32_t p9_treaddir(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count) {
    return fid_off_count(b, cap, P9_TREADDIR, tag, fid, off, count);
}

uint32_t p9_twrite(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count) {
    if (cap < P9_TWRITE_HDR || count > cap - P9_TWRITE_HDR) return 0;
    struct wr w = begin(b, cap, P9_TWRITE, tag);
    put(&w, fid, 4);
    put(&w, off, 8);
    put(&w, count, 4);
    return finish(&w, count);
}

uint32_t p9_tunlinkat(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t dfid, const char *name, uint16_t nlen,
                      uint32_t flags) {
    struct wr w = begin(b, cap, P9_TUNLINKAT, tag);
    put(&w, dfid, 4);
    put_str(&w, name, nlen);
    put(&w, flags, 4);
    return finish(&w, 0);
}

uint32_t p9_trenameat(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t odfid, const char *oname, uint16_t olen,
                      uint32_t ndfid, const char *nname, uint16_t nlen) {
    struct wr w = begin(b, cap, P9_TRENAMEAT, tag);
    put(&w, odfid, 4);
    put_str(&w, oname, olen);
    put(&w, ndfid, 4);
    put_str(&w, nname, nlen);
    return finish(&w, 0);
}

uint32_t p9_tfsync(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint32_t datasync) {
    struct wr w = begin(b, cap, P9_TFSYNC, tag);
    put(&w, fid, 4);
    put(&w, datasync, 4);
    return finish(&w, 0);
}

/* ---- reading ---- */
struct rd {
    const uint8_t *b;
    uint32_t len, pos;
    int bad;
};

static uint64_t get(struct rd *r, int bytes) {
    if (r->bad || r->len - r->pos < (uint32_t)bytes) {
        r->bad = 1;
        return 0;
    }
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) v |= (uint64_t)r->b[r->pos++] << (8 * i);
    return v;
}

/* A string: its bytes stay in the buffer. */
static const char *get_str(struct rd *r, uint16_t *len) {
    uint16_t n = (uint16_t)get(r, 2);
    if (r->bad || r->len - r->pos < n) {
        r->bad = 1;
        *len = 0;
        return 0;
    }
    const char *s = (const char *)(r->b + r->pos);
    r->pos += n;
    *len = n;
    return s;
}

static void get_qid(struct rd *r, struct p9_qid *q) {
    q->type = (uint8_t)get(r, 1);
    q->version = (uint32_t)get(r, 4);
    q->path = get(r, 8);
}

/* The header: 0 and a reader at the body, the Rlerror's error, or C2O_EIO. */
static int open_reply(const uint8_t *b, uint32_t len, uint8_t ttype, uint16_t tag, struct rd *r) {
    *r = (struct rd){ b, len, 0, 0 };
    uint32_t size = (uint32_t)get(r, 4);
    uint8_t type = (uint8_t)get(r, 1);
    uint16_t t = (uint16_t)get(r, 2);
    if (r->bad || size != len || t != tag) return C2O_EIO;
    if (type == P9_RLERROR && ttype != P9_TVERSION) {
        uint32_t e = (uint32_t)get(r, 4);
        if (r->bad || r->pos != len) return C2O_EIO;
        return p9_error(e);
    }
    if (type != (uint8_t)(ttype + 1)) return C2O_EIO;
    return 0;
}

static int done(const struct rd *r) { return r->bad || r->pos != r->len ? C2O_EIO : 0; }

int p9_rcheck(const uint8_t *b, uint32_t len, uint8_t ttype, uint16_t tag) {
    struct rd r;
    int e = open_reply(b, len, ttype, tag, &r);
    return e ? e : done(&r);
}

int p9_rversion(const uint8_t *b, uint32_t len, uint32_t *msize, char *version, uint32_t vcap) {
    struct rd r;
    int e = open_reply(b, len, P9_TVERSION, P9_NOTAG, &r);
    if (e) return e;
    *msize = (uint32_t)get(&r, 4);
    uint16_t n;
    const char *s = get_str(&r, &n);
    if ((e = done(&r)) || n >= vcap) return C2O_EIO;
    for (uint16_t i = 0; i < n; i++) version[i] = s[i];
    version[n] = 0;
    return 0;
}

int p9_rqid(const uint8_t *b, uint32_t len, uint8_t ttype, uint16_t tag, struct p9_qid *q) {
    struct rd r;
    int e = open_reply(b, len, ttype, tag, &r);
    if (e) return e;
    get_qid(&r, q);
    return done(&r);
}

int p9_rwalk(const uint8_t *b, uint32_t len, uint16_t tag, uint16_t *nwqid, struct p9_qid *qids) {
    struct rd r;
    int e = open_reply(b, len, P9_TWALK, tag, &r);
    if (e) return e;
    uint16_t n = (uint16_t)get(&r, 2);
    if (n > P9_MAXWELEM) return C2O_EIO;
    for (uint16_t i = 0; i < n; i++) get_qid(&r, &qids[i]);
    *nwqid = n;
    return done(&r);
}

int p9_ropen(const uint8_t *b, uint32_t len, uint8_t ttype, uint16_t tag, struct p9_qid *q, uint32_t *iounit) {
    struct rd r;
    int e = open_reply(b, len, ttype, tag, &r);
    if (e) return e;
    get_qid(&r, q);
    *iounit = (uint32_t)get(&r, 4);
    return done(&r);
}

int p9_rgetattr(const uint8_t *b, uint32_t len, uint16_t tag, struct p9_attr *a) {
    struct rd r;
    int e = open_reply(b, len, P9_TGETATTR, tag, &r);
    if (e) return e;
    a->valid = get(&r, 8);
    get_qid(&r, &a->qid);
    a->mode = (uint32_t)get(&r, 4);
    a->uid = (uint32_t)get(&r, 4);
    a->gid = (uint32_t)get(&r, 4);
    a->nlink = get(&r, 8);
    a->rdev = get(&r, 8);
    a->size = get(&r, 8);
    a->blksize = get(&r, 8);
    a->blocks = get(&r, 8);
    a->atime_sec = get(&r, 8);
    a->atime_nsec = get(&r, 8);
    a->mtime_sec = get(&r, 8);
    a->mtime_nsec = get(&r, 8);
    a->ctime_sec = get(&r, 8);
    a->ctime_nsec = get(&r, 8);
    a->btime_sec = get(&r, 8);
    a->btime_nsec = get(&r, 8);
    a->gen = get(&r, 8);
    a->data_version = get(&r, 8);
    return done(&r);
}

int p9_rstatfs(const uint8_t *b, uint32_t len, uint16_t tag, struct p9_statfs *s) {
    struct rd r;
    int e = open_reply(b, len, P9_TSTATFS, tag, &r);
    if (e) return e;
    s->type = (uint32_t)get(&r, 4);
    s->bsize = (uint32_t)get(&r, 4);
    s->blocks = get(&r, 8);
    s->bfree = get(&r, 8);
    s->bavail = get(&r, 8);
    s->files = get(&r, 8);
    s->ffree = get(&r, 8);
    s->fsid = get(&r, 8);
    s->namelen = (uint32_t)get(&r, 4);
    return done(&r);
}

int p9_rdata(const uint8_t *b, uint32_t len, uint8_t ttype, uint16_t tag, uint32_t asked, const uint8_t **data,
             uint32_t *count) {
    struct rd r;
    int e = open_reply(b, len, ttype, tag, &r);
    if (e) return e;
    uint32_t n = (uint32_t)get(&r, 4);
    if (r.bad || n > asked || r.len - r.pos != n) return C2O_EIO;
    *data = r.b + r.pos;
    *count = n;
    return 0;
}

int p9_rwrite(const uint8_t *b, uint32_t len, uint16_t tag, uint32_t asked, uint32_t *count) {
    struct rd r;
    int e = open_reply(b, len, P9_TWRITE, tag, &r);
    if (e) return e;
    uint32_t n = (uint32_t)get(&r, 4);
    if ((e = done(&r)) || n > asked) return C2O_EIO;
    *count = n;
    return 0;
}

int p9_rreadlink(const uint8_t *b, uint32_t len, uint16_t tag, const char **target, uint16_t *tlen) {
    struct rd r;
    int e = open_reply(b, len, P9_TREADLINK, tag, &r);
    if (e) return e;
    *target = get_str(&r, tlen);
    return done(&r);
}

int p9_dirent_next(const uint8_t *data, uint32_t count, uint32_t *pos, struct p9_dirent *e) {
    if (*pos == count) return 0;
    struct rd r = { data, count, *pos, 0 };
    get_qid(&r, &e->qid);
    e->offset = get(&r, 8);
    e->type = (uint8_t)get(&r, 1);
    e->name = get_str(&r, &e->name_len);
    if (r.bad) return C2O_EIO;
    *pos = r.pos;
    return 1;
}

int p9_error(uint32_t ecode) {
    switch (ecode) {
    case 1: case 13: return C2O_EROFS;          /* EPERM, EACCES: the host doesn't allow it */
    case 2: return C2O_ENOENT;
    case 5: return C2O_EIO;
    case 9: return C2O_EBADF;
    case 12: return C2O_ENOMEM;
    case 17: return C2O_EEXIST;
    case 18: return C2O_EXDEV;
    case 20: return C2O_ENOTDIR;
    case 21: return C2O_EISDIR;
    case 22: return C2O_EINVAL;
    case 27: case 28: return C2O_ENOSPC;        /* EFBIG, ENOSPC */
    case 30: return C2O_EROFS;
    case 36: return C2O_ENAMETOOLONG;
    case 38: case 95: return C2O_ENOSYS;        /* ENOSYS, EOPNOTSUPP */
    case 39: return C2O_ENOTEMPTY;
    case 40: return C2O_ELOOP;
    default: return C2O_EIO;
    }
}
