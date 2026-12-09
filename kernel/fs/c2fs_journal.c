/* c2fs's journal (disk lane D5, decision 027; format section 8): the
 * running transaction, commits, checkpoints, replay, and the superblock
 * written home. Ordered mode: a commit first writes every dirty block
 * that isn't in the running transaction (file data, and metadata of
 * transactions already committed) and flushes, then the transaction's
 * descriptor and copy blocks, a flush, the commit block, a flush. The
 * running transaction's blocks are pinned in the cache until then, so
 * none reaches its home first. The log is used linearly from offset 0
 * and reset by each checkpoint. Our own code. */
#define C2FS_WRITER
#include "c2fs_int.h"
#include "c2o_abi.h"
#include "gpt.h"                  /* crc32c */

uint32_t c2j_crc(struct c2w *w, uint64_t number, const uint8_t *d, size_t n, size_t field) {
    return c2fs_crc(w->fs.seed, number, d, n, field);
}

void c2j_fail(struct c2w *w) {
    w->ro = 1;
}

/* ---- the superblock ---- */

/* The superblock image for block at: the one read at mount with the fields we keep in memory. */
static void sb_image(struct c2w *w, uint8_t *out, uint64_t at) {
    struct c2fs_sb *s = &w->fs.sb;
    mzero(out, C2FS_BS);
    mcopy(out, w->sbimg, 512);
    st64(out + 24, s->incompat);
    st64(out + 96, s->orphan);
    st32(out + 104, s->state);
    st32(out + 108, s->mounts);
    st64(out + 112, s->jseq);
    st64(out + 120, s->jtail);
    st64(out + 128, s->jhead);
    st64(out + 208, (uint64_t)s->mounted);
    st64(out + 216, (uint64_t)s->written);
    s->free_blocks = w->free_b, s->free_inodes = w->free_i;
    st64(out + 224, s->free_blocks);
    st64(out + 232, s->free_inodes);
    st32(out + 508, c2j_crc(w, at, out, 512, 508));
}

int c2j_sb_write(struct c2w *w, int both, int flush) {
    struct bbuf *l[2];
    int n = 0, r = 0;
    uint64_t at[2] = { 1, w->fs.sb.blocks - 1 };
    for (int i = 0; i < (both ? 2 : 1); i++) {
        if ((r = bc_get(w->c, at[i], 0, &l[n]))) break;
        sb_image(w, l[n]->data, at[i]);
        bc_dirty(w->c, l[n]);
        n++;
    }
    if (!r) r = bc_write_list(w->c, l, n, flush);
    for (int i = 0; i < n; i++) bc_put(w->c, l[i]);
    if (r) c2j_fail(w);
    return r ? C2O_EIO : 0;
}

int c2j_sb_dirty(struct c2w *w) {
    struct bbuf *b;
    if (bc_get(w->c, 1, 0, &b)) {
        c2j_fail(w);
        return C2O_EIO;
    }
    sb_image(w, b->data, 1);
    int r = c2j_add(w, b);
    bc_put(w->c, b);
    return r;
}

/* ---- the running transaction ---- */

static uint32_t hslot(struct c2w *w, uint64_t blk) {
    return (uint32_t)((blk * 0x9E3779B97F4A7C15ull) >> 40) & (w->txh_size - 1);
}

int c2j_add(struct c2w *w, struct bbuf *b) {
    w->changes++;
    bc_dirty(w->c, b);
    uint32_t i = hslot(w, b->blk);
    while (w->txh[i]) {
        if (w->txh[i] == b->blk + 1) return 0;          /* already in it (and pinned) */
        i = (i + 1) & (w->txh_size - 1);
    }
    if (w->ntx >= w->max_tx) {                          /* a handle bigger than its credits: a bug */
        c2j_fail(w);
        return C2O_EIO;
    }
    w->txh[i] = b->blk + 1;
    bc_pin(w->c, b);
    w->tx[w->ntx++] = b;
    return 0;
}

int c2j_begin(struct c2w *w, uint32_t credits) {
    if (w->ro) return C2O_EROFS;
    if (credits > w->max_tx) credits = w->max_tx;
    if (w->ntx + credits > w->max_tx) return c2j_commit(w);
    return 0;
}

static uint32_t log_blocks(uint32_t n) { return n + (n + JD_TAGS - 1) / JD_TAGS + 1; }

void c2j_busy_clear(struct c2w *w) {
    for (uint32_t g = 0; g < w->fs.sb.groups; g++)
        if (w->busy[g]) {
            w->env.free(w->env.ctx, w->busy[g]);
            w->busy[g] = 0;
        }
    w->nbusy = 0;
}

/* Journal block at offset off, held and filled by fill(): written later as a batch. */
#define BATCH 16

int c2j_commit(struct c2w *w) {
    if (!w->ntx) return 0;
    if (w->ro) return C2O_EIO;
    if (w->env.on_commit) w->env.on_commit(w->env.ctx, w->seq);
    struct bcache *c = w->c;
    uint64_t J = w->fs.sb.jstart, seq = w->seq;
    uint32_t total = log_blocks(w->ntx);
    if (w->head + total > w->fs.sb.jlen) goto fail;     /* the invariant: room after every commit */
    /* 1. Ordered data (and metadata committed before): home, flushed. */
    if (bc_sync(c)) goto fail;
    /* 2. Descriptors and copies, then a flush. */
    uint8_t num[8];
    st64(num, seq);
    uint32_t body = crc32c(w->fs.seed, num, 8);
    uint64_t off = w->head;
    struct bbuf *batch[BATCH];
    int nb = 0;
    for (uint32_t i = 0; i < w->ntx; i += JD_TAGS) {
        uint32_t cnt = w->ntx - i < JD_TAGS ? w->ntx - i : JD_TAGS;
        struct bbuf *d;
        if (bc_get(c, J + off++, 0, &d)) goto fail_batch;
        mzero(d->data, C2FS_BS);
        st32(d->data, JD_MAGIC);
        st64(d->data + 8, seq);
        st32(d->data + 16, cnt);
        for (uint32_t k = 0; k < cnt; k++) st64(d->data + 32 + 8 * k, w->tx[i + k]->blk);
        st32(d->data + 4, c2j_crc(w, seq, d->data, C2FS_BS, 4));
        body = crc32c(body, d->data, C2FS_BS);
        bc_dirty(c, d);
        batch[nb++] = d;
        for (uint32_t k = 0; k < cnt; k++) {
            if (nb == BATCH) {
                int r = bc_write_list(c, batch, nb, 0);
                while (nb) bc_put(c, batch[--nb]);
                if (r) goto fail;
            }
            struct bbuf *b;
            if (bc_get(c, J + off++, 0, &b)) goto fail_batch;
            mcopy(b->data, w->tx[i + k]->data, C2FS_BS);
            body = crc32c(body, b->data, C2FS_BS);
            bc_dirty(c, b);
            batch[nb++] = b;
        }
        if (nb == BATCH) {
            int r = bc_write_list(c, batch, nb, 0);
            while (nb) bc_put(c, batch[--nb]);
            if (r) goto fail;
        }
    }
    {
        int r = bc_write_list(c, batch, nb, 1);
        while (nb) bc_put(c, batch[--nb]);
        if (r) goto fail;
    }
    /* 3. The commit block, then a flush: durable. */
    {
        struct bbuf *cb;
        if (bc_get(c, J + off, 0, &cb)) goto fail;
        mzero(cb->data, C2FS_BS);
        st32(cb->data, JC_MAGIC);
        st64(cb->data + 8, seq);
        st32(cb->data + 16, total - 1);
        st32(cb->data + 20, body);
        st32(cb->data + 4, c2j_crc(w, seq, cb->data, C2FS_BS, 4));
        bc_dirty(c, cb);
        int r = bc_write_list(c, &cb, 1, 1);
        bc_put(c, cb);
        if (r) goto fail;
    }
    /* 4. Its blocks may go home now. */
    for (uint32_t i = 0; i < w->ntx; i++) bc_unpin(c, w->tx[i]);
    for (uint32_t i = 0; i < w->txh_size; i++) w->txh[i] = 0;
    w->ntx = 0;
    w->head += total;
    w->seq++;
    w->st.commits++;
    /* Room for the largest transaction after this one, or a checkpoint now. */
    if (w->fs.sb.jlen - w->head < w->max_log) return c2j_checkpoint(w);
    return 0;
fail_batch:
    while (nb) bc_put(c, batch[--nb]);
fail:
    c2j_fail(w);
    return C2O_EIO;
}

int c2j_checkpoint(struct c2w *w) {
    int r = c2j_commit(w);
    if (r) return r;
    if (w->ro) return C2O_EIO;
    /* Everything committed goes home and is flushed; then the log is empty. */
    if (bc_sync(w->c)) {
        c2j_fail(w);
        return C2O_EIO;
    }
    w->fs.sb.jseq = w->seq;
    w->fs.sb.jtail = w->fs.sb.jhead = 0;
    w->head = 0;
    if ((r = c2j_sb_write(w, 1, 1))) return r;
    c2j_busy_clear(w);
    w->st.checkpoints++;
    return 0;
}

/* ---- replay ---- */

static int home_ok(struct c2w *w, uint64_t b) {
    const struct c2fs_sb *s = &w->fs.sb;
    return b >= 1 && b < s->blocks - 1 && !(b >= s->jstart && b < s->jstart + s->jlen);
}

/* One journal block, checked as a record of transaction seq: its magic (0 if neither). */
static uint32_t jrec(struct c2w *w, uint64_t off, uint64_t seq, struct bbuf **out) {
    *out = 0;
    if (off >= w->fs.sb.jlen) return 0;
    struct bbuf *b;
    if (bc_get(w->c, w->fs.sb.jstart + off, 1, &b)) {
        w->jio = 1;                                     /* not the end of the log: an error */
        return 0;
    }
    uint32_t m = le32(b->data);
    if ((m != JD_MAGIC && m != JC_MAGIC) || le64(b->data + 8) != seq ||
        c2j_crc(w, seq, b->data, C2FS_BS, 4) != le32(b->data + 4)) {
        bc_put(w->c, b);
        return 0;
    }
    *out = b;
    return m;
}

/* Is the transaction at off whole? Its length in log blocks, or 0. */
static uint32_t tx_valid(struct c2w *w, uint64_t off, uint64_t seq) {
    uint8_t num[8];
    st64(num, seq);
    uint32_t body = crc32c(w->fs.seed, num, 8);
    uint64_t at = off;
    for (;;) {
        struct bbuf *d;
        uint32_t m = jrec(w, at, seq, &d);
        if (!m) return 0;
        if (m == JC_MAGIC) {
            int ok = at > off && le32(d->data + 16) == at - off && le32(d->data + 20) == body;
            bc_put(w->c, d);
            return ok ? (uint32_t)(at - off + 1) : 0;
        }
        uint32_t cnt = le32(d->data + 16);
        int ok = cnt >= 1 && cnt <= JD_TAGS && at + 1 + cnt < w->fs.sb.jlen;
        for (uint32_t k = 0; ok && k < cnt; k++) ok = home_ok(w, le64(d->data + 32 + 8 * k));
        if (ok) body = crc32c(body, d->data, C2FS_BS);
        bc_put(w->c, d);
        if (!ok) return 0;
        for (uint32_t k = 0; k < cnt; k++) {
            struct bbuf *b;
            if (bc_get(w->c, w->fs.sb.jstart + at + 1 + k, 1, &b)) {
                w->jio = 1;
                return 0;
            }
            body = crc32c(body, b->data, C2FS_BS);
            bc_put(w->c, b);
        }
        at += 1 + cnt;
    }
}

static int tx_apply(struct c2w *w, uint64_t off, uint32_t len) {
    uint64_t at = off, end = off + len - 1;           /* the commit block */
    while (at < end) {
        struct bbuf *d;
        if (bc_get(w->c, w->fs.sb.jstart + at, 1, &d)) return C2O_EIO;
        uint32_t cnt = le32(d->data + 16);
        for (uint32_t k = 0; k < cnt; k++) {
            uint64_t home = le64(d->data + 32 + 8 * k);
            struct bbuf *src, *dst;
            if (bc_get(w->c, w->fs.sb.jstart + at + 1 + k, 1, &src)) {
                bc_put(w->c, d);
                return C2O_EIO;
            }
            if (bc_get(w->c, home, 0, &dst)) {
                bc_put(w->c, src);
                bc_put(w->c, d);
                return C2O_EIO;
            }
            mcopy(dst->data, src->data, C2FS_BS);
            bc_dirty(w->c, dst);
            bc_put(w->c, dst);
            bc_put(w->c, src);
        }
        bc_put(w->c, d);
        at += 1 + cnt;
    }
    return 0;
}

/* Replay every whole transaction from the tail; then the superblock says the log is empty. */
int c2j_replay(struct c2w *w) {
    uint64_t off = w->fs.sb.jtail, seq = w->fs.sb.jseq;
    uint32_t len;
    while ((len = tx_valid(w, off, seq))) {
        if (tx_apply(w, off, len)) return C2O_EIO;
        w->st.replayed++;
        off += len;
        seq++;
    }
    if (w->jio) return C2O_EIO;                         /* committed work may lie past it: refuse the mount */
    if (bc_sync(w->c)) return C2O_EIO;
    /* A replayed superblock is the newer one: read it again (keeping the
     * one we had if it is not a valid superblock). */
    struct bbuf *b;
    if (bc_get(w->c, 1, 1, &b)) return C2O_EIO;
    struct c2fs t = w->fs;
    if (c2fs_i_check_sb(&t, b->data, 1) == 0) {
        w->fs.sb = t.sb;
        mcopy(w->sbimg, b->data, 512);
    }
    bc_put(w->c, b);
    w->fs.sb.jseq = seq;
    w->fs.sb.jtail = w->fs.sb.jhead = 0;
    w->seq = seq;
    w->head = 0;
    return 0;
}
