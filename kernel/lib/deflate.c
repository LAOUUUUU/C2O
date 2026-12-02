/* zlib compressor: LZ77 (hash chains, greedy) and one deflate block with
 * fixed or dynamic Huffman codes, whichever is shorter. Our own code,
 * written from RFC 1950 (zlib) and RFC 1951 (deflate).
 *
 * Panic-safe: no heap, no locks, static scratch (one caller at a time),
 * small stack frames, output depends only on the input. */
#include "deflate.h"
#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

#define HASH_BITS 12
#define HASH_SIZE (1 << HASH_BITS)
#define NONE 0xffffu
#define MAX_CHAIN 64
#define MIN_MATCH 3
#define MAX_MATCH 258
#define LL_MAX_BITS 15   /* literal/length and distance codes: 4-bit length fields (RFC 1951 3.2.7) */
#define CL_MAX_BITS 7    /* the code length code: 3-bit length fields */

_Static_assert(DEFLATE_MAX_IN <= 32768, "positions are 16-bit and distances at most 32768");

static uint16_t hhead[HASH_SIZE];
static uint16_t hprev[DEFLATE_MAX_IN];
/* A literal is its byte (< 256); a match is len << 16 | dist (len >= 3). */
static uint32_t tokens[DEFLATE_MAX_IN];
static int ntok;

/* ---- the RFC 1951 length and distance tables ---- */
static const uint16_t len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                       35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                       3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                        8193, 12289, 16385, 24577 };
static const uint8_t dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
/* The order code length code lengths are sent in. */
static const uint8_t cl_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

static int len_code(unsigned len) {      /* index 0-28 (symbol 257 + index) */
    int i = 28;
    while (len_base[i] > len) i--;
    return i;
}
static int dist_code(unsigned dist) {
    int i = 29;
    while (dist_base[i] > dist) i--;
    return i;
}

/* ---- LZ77 ---- */
static unsigned hash3(const uint8_t *p) {
    uint32_t v = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    return (v * 2654435761u) >> (32 - HASH_BITS);
}

static void insert(const uint8_t *in, size_t n, size_t i) {
    if (i + MIN_MATCH > n) return;
    unsigned h = hash3(in + i);
    hprev[i] = hhead[h];
    hhead[h] = (uint16_t)i;
}

static void lz77(const uint8_t *in, size_t n) {
    memset(hhead, 0xff, sizeof hhead);
    ntok = 0;
    size_t i = 0;
    while (i < n) {
        unsigned best = 0, bdist = 0;
        if (i + MIN_MATCH <= n) {
            unsigned cand = hhead[hash3(in + i)];
            size_t maxlen = n - i < MAX_MATCH ? n - i : MAX_MATCH;
            for (int chain = 0; cand != NONE && chain < MAX_CHAIN; chain++, cand = hprev[cand]) {
                unsigned l = 0;
                while (l < maxlen && in[cand + l] == in[i + l]) l++;
                if (l > best) {
                    best = l;
                    bdist = (unsigned)(i - cand);
                    if (l == maxlen) break;
                }
            }
        }
        if (best >= MIN_MATCH) {
            tokens[ntok++] = best << 16 | bdist;
            for (size_t k = 0; k < best; k++) insert(in, n, i + k);
            i += best;
        } else {
            tokens[ntok++] = in[i];
            insert(in, n, i);
            i++;
        }
    }
}

/* ---- Huffman code lengths, limited to maxbits ---- */
#define MAX_SYMS 288
static uint32_t hfreq[2 * MAX_SYMS];
static int16_t hparent[2 * MAX_SYMS];
static uint8_t hdone[2 * MAX_SYMS];

static void code_lengths(const uint32_t *freq_in, int n, int maxbits, uint8_t *lens) {
    uint32_t f[MAX_SYMS];
    int used = 0;
    for (int i = 0; i < n; i++) { f[i] = freq_in[i]; used += f[i] != 0; }
    memset(lens, 0, (size_t)n);
    if (used == 0) return;
    if (used == 1) {    /* a lone code: add a second so the code is complete */
        for (int i = 0; i < n; i++)
            if (!f[i]) { f[i] = 1; break; }
    }
    for (;;) {
        int nodes = n;
        for (int i = 0; i < n; i++) { hfreq[i] = f[i]; hparent[i] = -1; hdone[i] = f[i] == 0; }
        for (;;) {
            int a = -1, b = -1;
            for (int i = 0; i < nodes; i++) {
                if (hdone[i]) continue;
                if (a < 0 || hfreq[i] < hfreq[a]) { b = a; a = i; }
                else if (b < 0 || hfreq[i] < hfreq[b]) b = i;
            }
            if (b < 0) break;                  /* a is the root */
            hfreq[nodes] = hfreq[a] + hfreq[b];
            hparent[nodes] = -1;
            hdone[nodes] = 0;
            hparent[a] = hparent[b] = (int16_t)nodes;
            hdone[a] = hdone[b] = 1;
            nodes++;
        }
        int worst = 0;
        for (int i = 0; i < n; i++) {
            if (!f[i]) continue;
            int d = 0;
            for (int p = hparent[i]; p >= 0; p = hparent[p]) d++;
            lens[i] = (uint8_t)d;
            if (d > worst) worst = d;
        }
        if (worst <= maxbits) return;
        for (int i = 0; i < n; i++)            /* flatten and try again */
            if (f[i]) f[i] = (f[i] >> 1) | 1;
    }
}

/* Canonical codes from lengths (RFC 1951 3.2.2). */
static void canonical(const uint8_t *lens, int n, uint16_t *codes) {
    uint16_t count[16] = { 0 }, next[16];
    for (int i = 0; i < n; i++) count[lens[i]]++;
    count[0] = 0;
    uint16_t code = 0;
    for (int b = 1; b < 16; b++) {
        code = (uint16_t)((code + count[b - 1]) << 1);
        next[b] = code;
    }
    for (int i = 0; i < n; i++)
        codes[i] = lens[i] ? next[lens[i]]++ : 0;
}

/* ---- bit output, least significant bit first ---- */
static uint8_t *obuf;
static size_t ocap, opos;
static uint32_t obits;
static int onbits, ofull;

static void put_bits(uint32_t v, int n) {
    obits |= v << onbits;
    onbits += n;
    while (onbits >= 8) {
        if (opos < ocap) obuf[opos++] = (uint8_t)obits;
        else ofull = 1;
        obits >>= 8;
        onbits -= 8;
    }
}
/* Huffman codes go most significant bit first. */
static void put_code(uint32_t code, int len) {
    uint32_t r = 0;
    for (int i = 0; i < len; i++) r |= ((code >> i) & 1) << (len - 1 - i);
    put_bits(r, len);
}
static void put_byte(uint8_t b) { put_bits(b, 8); }

/* ---- the block ---- */
static uint32_t f_ll[286], f_d[30];
static uint8_t l_ll[288], l_d[30], l_cl[19];
static uint16_t c_ll[288], c_d[30], c_cl[19];
static uint8_t cl_syms[286 + 30];     /* run-length coded lengths: symbol */
static uint8_t cl_extra[286 + 30];    /* and its extra bits' value */
static int ncl;

static void fixed_lengths(void) {
    for (int i = 0; i < 288; i++) l_ll[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    for (int i = 0; i < 30; i++) l_d[i] = 5;
}

/* Bits for the tokens with the current l_ll/l_d. */
static long body_bits(void) {
    long bits = l_ll[256];
    for (int t = 0; t < ntok; t++) {
        uint32_t k = tokens[t];
        if (k < 256) { bits += l_ll[k]; continue; }
        int lc = len_code(k >> 16), dc = dist_code(k & 0xffff);
        bits += l_ll[257 + lc] + len_extra[lc] + l_d[dc] + dist_extra[dc];
    }
    return bits;
}

/* Run-length code the lengths of hlit + hdist codes (symbols 16, 17, 18). */
static void rle_lengths(int hlit, int hdist) {
    static uint8_t all[286 + 30];
    int n = 0;
    for (int i = 0; i < hlit; i++) all[n++] = l_ll[i];
    for (int i = 0; i < hdist; i++) all[n++] = l_d[i];
    ncl = 0;
    for (int i = 0; i < n;) {
        int run = 1;
        while (i + run < n && all[i + run] == all[i]) run++;
        if (all[i] == 0 && run >= 3) {
            int r = run > 138 ? 138 : run;
            if (r >= 11) { cl_syms[ncl] = 18; cl_extra[ncl++] = (uint8_t)(r - 11); }
            else { cl_syms[ncl] = 17; cl_extra[ncl++] = (uint8_t)(r - 3); }
            i += r;
        } else if (all[i] != 0 && run >= 4) {
            cl_syms[ncl] = all[i]; cl_extra[ncl++] = 0;
            int r = run - 1 > 6 ? 6 : run - 1;
            cl_syms[ncl] = 16; cl_extra[ncl++] = (uint8_t)(r - 3);
            i += 1 + r;
        } else {
            cl_syms[ncl] = all[i]; cl_extra[ncl++] = 0;
            i++;
        }
    }
}

static const uint8_t cl_extra_bits[19] = { [16] = 2, [17] = 3, [18] = 7 };

/* Builds the dynamic code; returns its header's bits, sets hlit/hdist/hclen. */
static long dynamic_header(int *hlit, int *hdist, int *hclen) {
    code_lengths(f_ll, 286, LL_MAX_BITS, l_ll);
    l_ll[286] = l_ll[287] = 0;          /* never sent: must not shift the canonical codes */
    code_lengths(f_d, 30, LL_MAX_BITS, l_d);
    int nl = 286, nd = 30;
    while (nl > 257 && !l_ll[nl - 1]) nl--;
    while (nd > 1 && !l_d[nd - 1]) nd--;
    rle_lengths(nl, nd);
    uint32_t f_cl[19] = { 0 };
    for (int i = 0; i < ncl; i++) f_cl[cl_syms[i]]++;
    code_lengths(f_cl, 19, CL_MAX_BITS, l_cl);
    int nc = 19;
    while (nc > 4 && !l_cl[cl_order[nc - 1]]) nc--;
    long bits = 5 + 5 + 4 + 3L * nc;
    for (int i = 0; i < ncl; i++) bits += l_cl[cl_syms[i]] + cl_extra_bits[cl_syms[i]];
    *hlit = nl;
    *hdist = nd;
    *hclen = nc;
    return bits;
}

static void write_tokens(void) {
    for (int t = 0; t < ntok; t++) {
        uint32_t k = tokens[t];
        if (k < 256) { put_code(c_ll[k], l_ll[k]); continue; }
        unsigned len = k >> 16, dist = k & 0xffff;
        int lc = len_code(len), dc = dist_code(dist);
        put_code(c_ll[257 + lc], l_ll[257 + lc]);
        put_bits(len - len_base[lc], len_extra[lc]);
        put_code(c_d[dc], l_d[dc]);
        put_bits(dist - dist_base[dc], dist_extra[dc]);
    }
    put_code(c_ll[256], l_ll[256]);
}

uint32_t adler32(const uint8_t *p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    return b << 16 | a;
}

long zlib_compress(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (n > DEFLATE_MAX_IN || (n && !in) || !out) return -1;
    lz77(in, n);

    memset(f_ll, 0, sizeof f_ll);
    memset(f_d, 0, sizeof f_d);
    for (int t = 0; t < ntok; t++) {
        uint32_t k = tokens[t];
        if (k < 256) { f_ll[k]++; continue; }
        f_ll[257 + len_code(k >> 16)]++;
        f_d[dist_code(k & 0xffff)]++;
    }
    f_ll[256] = 1;

    int hlit, hdist, hclen;
    long dyn = dynamic_header(&hlit, &hdist, &hclen) + body_bits();
    /* l_ll/l_d now hold the dynamic code: keep them if it wins. */
    static uint8_t keep_ll[288], keep_d[30];
    memcpy(keep_ll, l_ll, sizeof keep_ll);
    memcpy(keep_d, l_d, sizeof keep_d);
    fixed_lengths();
    long fix = body_bits();
    int use_dynamic = dyn < fix;
    if (use_dynamic) {
        memcpy(l_ll, keep_ll, sizeof l_ll);
        memcpy(l_d, keep_d, sizeof l_d);
    }

    obuf = out;
    ocap = cap;
    opos = 0;
    obits = 0;
    onbits = 0;
    ofull = 0;
    put_byte(0x78);           /* CM 8 (deflate), CINFO 7 (32 KiB window) */
    put_byte(0x01);           /* FLEVEL 0, no dictionary; 0x7801 % 31 == 0 */
    put_bits(1, 1);           /* BFINAL */
    put_bits(use_dynamic ? 2 : 1, 2);
    if (use_dynamic) {
        canonical(l_cl, 19, c_cl);
        put_bits((uint32_t)(hlit - 257), 5);
        put_bits((uint32_t)(hdist - 1), 5);
        put_bits((uint32_t)(hclen - 4), 4);
        for (int i = 0; i < hclen; i++) put_bits(l_cl[cl_order[i]], 3);
        for (int i = 0; i < ncl; i++) {
            put_code(c_cl[cl_syms[i]], l_cl[cl_syms[i]]);
            if (cl_extra_bits[cl_syms[i]]) put_bits(cl_extra[i], cl_extra_bits[cl_syms[i]]);
        }
    }
    canonical(l_ll, 288, c_ll);
    canonical(l_d, 30, c_d);
    write_tokens();
    if (onbits) put_bits(0, 8 - onbits);
    uint32_t ad = adler32(in, n);
    for (int s = 24; s >= 0; s -= 8) put_byte((uint8_t)(ad >> s));
    return ofull ? -1 : (long)opos;
}
