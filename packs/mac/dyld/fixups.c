/* c2o-dyld (Mac track M2): the chained-fixup walker and the export-trie
 * reader. Pure code: everything comes in through struct cf_image and the
 * trie bytes, every read is bounds-checked (the blobs come from files),
 * and nothing here reads a pointer from static data, because dyld runs
 * cf_walk on itself before its own pointers are rebased (fixups.h).
 *
 * Layouts are facts of the public Mach-O format (the macOS SDK's
 * mach-o/fixup-chains.h and loader.h, read as documentation; our notes in
 * research/mac-track/EXTERNAL-fixups.md and docs/modules/mac-dyld.md).
 * Our own code. */
#include "fixups.h"

#define CF_HEADER_SIZE 28
#define START_NONE 0xffffu
#define START_MULTI 0x8000u

/* ---- the header and imports ---- */
struct hdr {
    uint32_t starts, imports, symbols, count, ifmt, sfmt;
};

static int header(const struct cf_image *im, struct hdr *h) {
    const uint8_t *b = im->blob;
    if (!b || im->blob_size < CF_HEADER_SIZE || im->blob_size > 0xffffffffu) return -CF_E_HEADER;
    if (cf_rd32(b) != 0) return -CF_E_HEADER;   /* fixups_version */
    h->starts = cf_rd32(b + 4);
    h->imports = cf_rd32(b + 8);
    h->symbols = cf_rd32(b + 12);
    h->count = cf_rd32(b + 16);
    h->ifmt = cf_rd32(b + 20);
    h->sfmt = cf_rd32(b + 24);
    if (h->starts < CF_HEADER_SIZE || h->starts > im->blob_size - 4) return -CF_E_HEADER;
    if (h->sfmt != 0) return -CF_E_SYMBOLS_FORMAT;
    uint64_t esz = h->ifmt == 1 ? 4 : h->ifmt == 2 ? 8 : h->ifmt == 3 ? 16 : 0;
    if (!esz) return -CF_E_IMPORTS;
    if (h->imports > im->blob_size || (uint64_t)h->count * esz > im->blob_size - h->imports) return -CF_E_IMPORTS;
    if (h->symbols > im->blob_size) return -CF_E_IMPORTS;
    return 0;
}

int cf_check(const struct cf_image *im, uint32_t *count) {
    struct hdr h;
    int r = header(im, &h);
    if (r) return r;
    *count = h.count;
    return 0;
}

int cf_import(const struct cf_image *im, uint32_t i, struct cf_import *out) {
    struct hdr h;
    int r = header(im, &h);
    if (r) return r;
    if (i >= h.count) return -CF_E_ORDINAL;
    const uint8_t *e;
    uint64_t name;
    if (h.ifmt == 3) {
        e = im->blob + h.imports + (uint64_t)i * 16;
        uint64_t v = cf_rd64(e);
        uint32_t ord = (uint32_t)(v & 0xffff);
        out->ordinal = ord > 0xfff0 ? (int)ord - 0x10000 : (int)ord;   /* 0xfff1..0xffff are -15..-1 */
        out->weak = (int)((v >> 16) & 1);
        name = v >> 32;
        out->addend = (int64_t)cf_rd64(e + 8);
    } else {
        e = im->blob + h.imports + (uint64_t)i * (h.ifmt == 2 ? 8 : 4);
        uint32_t v = cf_rd32(e);
        uint32_t ord = v & 0xff;
        out->ordinal = ord > 0xf0 ? (int)ord - 0x100 : (int)ord;       /* 0xf1..0xff are -15..-1 */
        out->weak = (int)((v >> 8) & 1);
        name = v >> 9;
        out->addend = h.ifmt == 2 ? (int64_t)(int32_t)cf_rd32(e + 4) : 0;
    }
    /* The name: inside the pool, with its NUL inside the blob. */
    uint64_t at = (uint64_t)h.symbols + name;
    if (at >= im->blob_size) return -CF_E_NAME;
    for (uint64_t k = at; k < im->blob_size; k++)
        if (!im->blob[k]) {
            out->name = (const char *)im->blob + at;
            return 0;
        }
    return -CF_E_NAME;
}

/* ---- the chains ---- */
/* A rebase target (unslid) is inside some segment (its end included: a
 * pointer one past an array). */
static int inside(const struct cf_image *im, uint64_t a) {
    for (uint32_t i = 0; i < im->nseg; i++)
        if (im->seg[i].vmsize && a >= im->seg[i].vmaddr && a - im->seg[i].vmaddr <= im->seg[i].vmsize) return 1;
    return 0;
}

static int walk_page(const struct cf_image *im, const struct cf_seg *s, uint16_t fmt, uint64_t page_lo, uint64_t page_hi,
                     uint64_t loc, const uint64_t *value, uint32_t nvalue, uint64_t *done) {
    for (;;) {
        if (loc < page_lo || loc + 8 > page_hi || loc + 8 > s->vmsize) return -CF_E_LOCATION;
        if (!s->writable) return -CF_E_LOCATION;
        uint8_t *p = s->mem + loc;
        uint64_t v = cf_rd64(p), nv;
        uint64_t next = (v >> 51) & 0xfff;
        if (v >> 63) {
            uint32_t ord = (uint32_t)(v & 0xffffff);
            uint64_t addend = (v >> 24) & 0xff;      /* 0-255 */
            if ((v >> 32) & 0x7ffff) return -CF_E_RESERVED;
            if (!nvalue) return -CF_E_NO_BINDS;
            if (ord >= nvalue) return -CF_E_ORDINAL;
            nv = value[ord] + addend;
            if (im->bind_seen) im->bind_seen(im->ctx, p, ord);
        } else {
            uint64_t target = v & 0xfffffffffull, high8 = (v >> 36) & 0xff;
            if ((v >> 44) & 0x7f) return -CF_E_RESERVED;
            if (fmt == CF_PTR_64) {
                /* an unslid address; the top byte goes on after sliding */
                if (!inside(im, target)) return -CF_E_TARGET;
                nv = (target + im->slide) | high8 << 56;
            } else {
                /* an offset from the mach_header; the top byte before */
                if (target > ~0ull - im->base || !inside(im, im->base + target)) return -CF_E_TARGET;
                nv = (high8 << 56 | target) + im->base + im->slide;
            }
        }
        for (int k = 0; k < 8; k++) p[k] = (uint8_t)(nv >> (8 * k));
        (*done)++;
        if (!next) return 0;
        loc += next * 4;                              /* 4-byte stride for both formats */
    }
}

int cf_walk(const struct cf_image *im, const uint64_t *value, uint32_t nvalue, uint64_t *done) {
    struct hdr h;
    *done = 0;
    int r = header(im, &h);
    if (r) return r;
    const uint8_t *b = im->blob;
    uint64_t si = h.starts;
    uint32_t nseg = cf_rd32(b + si);
    if (nseg != im->nseg || nseg > CF_SEG_MAX) return -CF_E_SEG_COUNT;
    if ((uint64_t)nseg * 4 > im->blob_size - si - 4) return -CF_E_STARTS;
    for (uint32_t i = 0; i < nseg; i++) {
        uint32_t off = cf_rd32(b + si + 4 + (uint64_t)i * 4);
        if (!off) continue;
        uint64_t ss = si + off;
        if (ss < si || ss + 22 > im->blob_size) return -CF_E_STARTS;
        uint32_t size = cf_rd32(b + ss);
        uint16_t page_size = (uint16_t)(b[ss + 4] | b[ss + 5] << 8);
        uint16_t fmt = (uint16_t)(b[ss + 6] | b[ss + 7] << 8);
        uint64_t seg_off = cf_rd64(b + ss + 8);
        uint16_t pages = (uint16_t)(b[ss + 20] | b[ss + 21] << 8);
        if (size < 22 + 2u * pages || ss + 22 + 2u * pages > im->blob_size) return -CF_E_STARTS;
        if (fmt != CF_PTR_64 && fmt != CF_PTR_64_OFFSET) return -CF_E_FORMAT;
        const struct cf_seg *s = &im->seg[i];
        if (s->vmaddr < im->base || seg_off != s->vmaddr - im->base) return -CF_E_STARTS;
        if ((page_size != 0x4000 && page_size != 0x1000) || (uint64_t)pages * page_size > s->vmsize + page_size - 1)
            return -CF_E_PAGE;
        for (uint32_t pg = 0; pg < pages; pg++) {
            uint16_t start = (uint16_t)(b[ss + 22 + 2 * pg] | b[ss + 23 + 2 * pg] << 8);
            if (start == START_NONE) continue;
            if (start & START_MULTI || start >= page_size || start % 4) return -CF_E_PAGE;   /* MULTI: 32-bit formats only */
            uint64_t lo = (uint64_t)pg * page_size;
            if ((r = walk_page(im, s, fmt, lo, lo + page_size, lo + start, value, nvalue, done))) return r;
        }
    }
    return 0;
}

/* ---- export tries ---- */
/* A ULEB128 at *at (< end): 0, or -1 (past the end, or more than 64 bits). */
static int uleb(const uint8_t *t, uint64_t end, uint64_t *at, uint64_t *v) {
    uint64_t r = 0;
    for (int shift = 0;; shift += 7) {
        if (*at >= end || shift > 63) return -1;
        uint8_t c = t[(*at)++];
        uint64_t part = c & 0x7f;
        if (shift == 63 && part > 1) return -1;
        r |= part << shift;
        if (!(c & 0x80)) break;
    }
    *v = r;
    return 0;
}

int trie_find(const uint8_t *t, uint64_t size, const char *name, struct trie_export *out) {
    uint64_t node = 0;
    const char *rest = name;
    if (!size) return 0;
    for (uint64_t steps = 0; steps <= size; steps++) {
        uint64_t at = node, tsize;
        if (uleb(t, size, &at, &tsize) || tsize > size - at) return -1;
        if (!*rest) {
            if (!tsize) return 0;
            uint64_t end = at + tsize;
            if (uleb(t, end, &at, &out->flags)) return -1;
            out->value = out->other = 0;
            out->reexport_name = "";
            if (out->flags & TRIE_REEXPORT) {
                if (uleb(t, end, &at, &out->value)) return -1;
                uint64_t s = at;
                while (at < end && t[at]) at++;
                if (at >= end) return -1;
                out->reexport_name = (const char *)t + s;
            } else {
                if (uleb(t, end, &at, &out->value)) return -1;
                if (out->flags & TRIE_STUB_AND_RESOLVER && uleb(t, end, &at, &out->other)) return -1;
            }
            return 1;
        }
        at += tsize;
        if (at >= size) return 0;                     /* no children */
        uint8_t nchild = t[at++];
        uint64_t found = 0;
        for (uint8_t c = 0; c < nchild && !found; c++) {
            /* the label: matches a prefix of rest? */
            uint64_t k = 0;
            int match = 1;
            for (; at + k < size && t[at + k]; k++)
                if (match && rest[k] != (char)t[at + k]) match = 0;
            if (at + k >= size) return -1;            /* no NUL */
            uint64_t label = k;
            at += k + 1;
            uint64_t child;
            if (uleb(t, size, &at, &child)) return -1;
            if (match && label) {
                if (!child || child >= size) return -1;
                rest += label;
                node = child;
                found = 1;
            }
        }
        if (!found) return 0;
    }
    return -1;                                        /* longer than the trie: a loop */
}
