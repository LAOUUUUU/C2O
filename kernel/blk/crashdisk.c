/* The crash disk (disk lane D3, decision 027): a block device in memory
 * that keeps the image as of the last flush, the image reads see, and the
 * log of writes since that flush, so it can make any disk a power cut
 * could leave (crashdisk.h has the rules). Pure. Our own code. */
#include "crashdisk.h"

static void copy(uint8_t *d, const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}
static void zero(uint8_t *d, size_t n) {
    for (size_t i = 0; i < n; i++) d[i] = 0;
}

int cd_init(struct crashdisk *d, uint32_t bs, uint64_t nblocks, struct cd_mem mem) {
    if ((bs != 512 && bs != 4096) || !nblocks || nblocks > (1ull << 40) / bs) return -1;
    d->bs = bs;
    d->nblocks = nblocks;
    d->mem = mem;
    d->log = 0;
    d->nlog = d->caplog = 0;
    d->writes = d->flushes = 0;
    size_t bytes = (size_t)(nblocks * bs);
    d->durable = mem.alloc(bytes);
    d->current = mem.alloc(bytes);
    if (!d->durable || !d->current) {
        if (d->durable) mem.free(d->durable);
        if (d->current) mem.free(d->current);
        return -1;
    }
    zero(d->durable, bytes);
    zero(d->current, bytes);
    return 0;
}

static void drop_log(struct crashdisk *d) {
    for (uint32_t i = 0; i < d->nlog; i++) d->mem.free(d->log[i].data);
    d->nlog = 0;
}

void cd_fini(struct crashdisk *d) {
    drop_log(d);
    if (d->log) d->mem.free(d->log);
    d->mem.free(d->durable);
    d->mem.free(d->current);
    d->log = 0;
    d->caplog = 0;
}

int cd_write(struct crashdisk *d, uint64_t blk, const void *data) {
    if (blk >= d->nblocks) return -1;
    if (d->nlog == d->caplog) {
        uint32_t cap = d->caplog ? d->caplog * 2 : 64;
        struct cd_write *n = d->mem.alloc(cap * sizeof *n);
        if (!n) return -1;
        for (uint32_t i = 0; i < d->nlog; i++) n[i] = d->log[i];
        if (d->log) d->mem.free(d->log);
        d->log = n;
        d->caplog = cap;
    }
    uint8_t *c = d->mem.alloc(d->bs);
    if (!c) return -1;
    copy(c, data, d->bs);
    d->log[d->nlog].blk = blk;
    d->log[d->nlog].data = c;
    d->nlog++;
    copy(d->current + blk * d->bs, data, d->bs);
    d->writes++;
    return 0;
}

int cd_read(const struct crashdisk *d, uint64_t blk, void *out) {
    if (blk >= d->nblocks) return -1;
    copy(out, d->current + blk * d->bs, d->bs);
    return 0;
}

void cd_flush(struct crashdisk *d) {
    for (uint32_t i = 0; i < d->nlog; i++) copy(d->durable + d->log[i].blk * d->bs, d->log[i].data, d->bs);
    drop_log(d);
    d->flushes++;
}

uint32_t cd_pending(const struct crashdisk *d) { return d->nlog; }

void cd_crash_image(const struct crashdisk *d, uint8_t *out, const uint8_t *fate, const uint32_t *torn) {
    cd_crash_ordered(d, out, fate, torn, 0);
}

void cd_crash_ordered(const struct crashdisk *d, uint8_t *out, const uint8_t *fate, const uint32_t *torn,
                      const uint32_t *order) {
    copy(out, d->durable, (size_t)(d->nblocks * d->bs));
    for (uint32_t k = 0; k < d->nlog; k++) {
        uint32_t i = order ? order[k] : k;
        if (i >= d->nlog) continue;
        uint8_t *dst = out + d->log[i].blk * d->bs;
        const uint8_t *src = d->log[i].data;
        if (!fate || fate[i] == CD_LOST) continue;
        if (fate[i] == CD_KEPT) {
            copy(dst, src, d->bs);
        } else {
            for (uint32_t s = 0; s < d->bs / 512; s++)
                if (torn[i] >> s & 1) copy(dst + s * 512, src + s * 512, 512);
        }
    }
}

void cd_crash_subset(const struct crashdisk *d, uint8_t *out, uint64_t which) {
    copy(out, d->durable, (size_t)(d->nblocks * d->bs));
    for (uint32_t i = 0; i < d->nlog && i < 64; i++)
        if (which >> i & 1) copy(out + d->log[i].blk * d->bs, d->log[i].data, d->bs);
}

void cd_restart(struct crashdisk *d, const uint8_t *image) {
    size_t bytes = (size_t)(d->nblocks * d->bs);
    drop_log(d);
    copy(d->durable, image, bytes);
    copy(d->current, image, bytes);
}
