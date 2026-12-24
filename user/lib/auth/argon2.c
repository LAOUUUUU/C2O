/* Argon2 version 0x13. Our own code, written from RFC 9106: section 3.2
 * (the operation), 3.3 (H'), 3.4 (which block a new one refers to), 3.5 and
 * 3.6 (the compression function).
 *
 * The lanes are filled one after another. Within a slice they don't look at
 * each other's new blocks, so each auth_i_argon2_segment call could later
 * run on a thread of its own with the same result. */
#include "internal.h"

enum { SLICES = 4, VERSION = 0x13 };

const struct auth_params auth_params_large = { 65536, 3, 4 };   /* RFC 9106, second choice */
const struct auth_params auth_params_small = { 19456, 2, 1 };   /* OWASP's minimum */
const struct auth_params *auth_params_for(uint64_t ram_bytes) {
    return ram_bytes >= 1ull << 30 ? &auth_params_large : &auth_params_small;
}

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i);
}

/* ---- the variable-length hash H' ---- */
static void long_hash(void *out, uint32_t outlen, const void *in, size_t n) {
    uint8_t *o = out, len[4], v[64];
    struct auth_blake2b c;
    wr32(len, outlen);
    auth_blake2b_init(&c, outlen <= 64 ? outlen : 64, NULL, 0);
    auth_blake2b_update(&c, len, 4);
    auth_blake2b_update(&c, in, n);
    auth_blake2b_final(&c, v);
    /* Half of each hash goes out, until what is left fits in one. */
    while (outlen > 64) {
        memcpy(o, v, 32);
        o += 32;
        outlen -= 32;
        auth_blake2b_init(&c, outlen <= 64 ? outlen : 64, NULL, 0);
        auth_blake2b_update(&c, v, 64);
        auth_blake2b_final(&c, v);
    }
    memcpy(o, v, outlen);
    auth_wipe(v, sizeof v);
}

/* ---- the compression function ---- */
static inline uint64_t ror(uint64_t x, unsigned n) { return x >> n | x << (64 - n); }
static inline uint64_t mul_add(uint64_t a, uint64_t b) { return a + b + 2 * (uint64_t)(uint32_t)a * (uint32_t)b; }

static inline void gb(uint64_t *a, uint64_t *b, uint64_t *c, uint64_t *d) {
    *a = mul_add(*a, *b); *d = ror(*d ^ *a, 32);
    *c = mul_add(*c, *d); *b = ror(*b ^ *c, 24);
    *a = mul_add(*a, *b); *d = ror(*d ^ *a, 16);
    *c = mul_add(*c, *d); *b = ror(*b ^ *c, 63);
}

/* P on eight 16-byte registers: the first at r, the next ones `step` words
 * further each. */
static inline void permute(uint64_t *r, unsigned step) {
    uint64_t v[16];
    for (unsigned i = 0; i < 8; i++) { v[2 * i] = r[i * step]; v[2 * i + 1] = r[i * step + 1]; }
    gb(&v[0], &v[4], &v[8], &v[12]);
    gb(&v[1], &v[5], &v[9], &v[13]);
    gb(&v[2], &v[6], &v[10], &v[14]);
    gb(&v[3], &v[7], &v[11], &v[15]);
    gb(&v[0], &v[5], &v[10], &v[15]);
    gb(&v[1], &v[6], &v[11], &v[12]);
    gb(&v[2], &v[7], &v[8], &v[13]);
    gb(&v[3], &v[4], &v[9], &v[14]);
    for (unsigned i = 0; i < 8; i++) { r[i * step] = v[2 * i]; r[i * step + 1] = v[2 * i + 1]; }
}

/* out = G(x, y), or G(x, y) XOR out when `over`. out may be x or y. */
static void compress(const struct auth_block *x, const struct auth_block *y, struct auth_block *out, int over,
                     struct auth_block *z) {
    for (int i = 0; i < 128; i++) {
        uint64_t r = x->w[i] ^ y->w[i];
        z->w[i] = r;
        out->w[i] = over ? out->w[i] ^ r : r;
    }
    for (int i = 0; i < 8; i++) permute(z->w + 16 * i, 2);
    for (int i = 0; i < 8; i++) permute(z->w + 2 * i, 16);
    for (int i = 0; i < 128; i++) out->w[i] ^= z->w[i];
}

/* ---- the operation ---- */
size_t auth_argon2_blocks(const struct auth_params *c) {
    if (!c->t || !c->p || c->p >= 1u << 24 || c->m < 8 * c->p) return 0;
    return c->m / (SLICES * c->p) * (SLICES * c->p);
}

static void hash_part(struct auth_blake2b *c, const void *p, uint32_t n) {
    uint8_t len[4];
    wr32(len, n);
    auth_blake2b_update(c, len, 4);
    auth_blake2b_update(c, p, n);
}

int auth_i_argon2_start(struct auth_i_argon2 *a, uint32_t type, const struct auth_argon2 *in,
                        struct auth_block *mem, size_t nblocks, uint32_t outlen) {
    size_t blocks = auth_argon2_blocks(&in->cost);
    if (!blocks || outlen < 4) return AUTH_EINVAL;
    if (nblocks < blocks) return AUTH_ESPACE;
    a->b = mem;
    a->p = in->cost.p;
    a->t = in->cost.t;
    a->type = type;
    a->blocks = (uint32_t)blocks;
    a->lane_len = a->blocks / a->p;
    a->seg_len = a->lane_len / SLICES;
    a->outlen = outlen;

    struct auth_blake2b c;
    const uint32_t head[6] = { a->p, outlen, in->cost.m, a->t, VERSION, type };
    uint8_t le[24];
    for (int i = 0; i < 6; i++) wr32(le + 4 * i, head[i]);
    auth_blake2b_init(&c, 64, NULL, 0);
    auth_blake2b_update(&c, le, sizeof le);
    hash_part(&c, in->pw, in->pwlen);
    hash_part(&c, in->salt, in->saltlen);
    hash_part(&c, in->secret, in->secretlen);
    hash_part(&c, in->ad, in->adlen);
    auth_blake2b_final(&c, a->h0);

    uint8_t bytes[1024];
    for (uint32_t lane = 0; lane < a->p; lane++)
        for (uint32_t col = 0; col < 2; col++) {
            wr32(a->h0 + 64, col);
            wr32(a->h0 + 68, lane);
            long_hash(bytes, 1024, a->h0, 72);
            uint64_t *w = a->b[(size_t)lane * a->lane_len + col].w;
            for (int i = 0; i < 128; i++) {
                w[i] = 0;
                for (int k = 7; k >= 0; k--) w[i] = w[i] << 8 | bytes[8 * i + k];
            }
        }
    auth_wipe(bytes, sizeof bytes);
    return AUTH_OK;
}

void auth_i_argon2_segment(const struct auth_i_argon2 *a, uint32_t pass, uint32_t slice, uint32_t lane) {
    static const struct auth_block zero;
    struct { struct auth_block z, input, addr; } s;   /* work, and Argon2i's numbers */
    int fixed = a->type == AUTH_I_ARGON2I || (a->type == AUTH_I_ARGON2ID && !pass && slice < 2);
    if (fixed) {
        memset(&s.input, 0, sizeof s.input);
        const uint64_t id[6] = { pass, lane, slice, a->blocks, a->t, a->type };
        memcpy(s.input.w, id, sizeof id);
    }
    struct auth_block *row = a->b + (size_t)lane * a->lane_len;
    uint32_t start = slice * a->seg_len, first = pass || slice ? 0 : 2;
    /* What another block may be: the segments finished before this one, */
    uint32_t done = pass ? 3 * a->seg_len : start;
    /* counted from the oldest (round the end of the lane). */
    uint32_t oldest = pass ? (slice + 1) * a->seg_len : 0;

    for (uint32_t i = 0; i < a->seg_len; i++) {
        if (fixed && i % 128 == 0) {
            s.input.w[6]++;
            compress(&zero, &s.input, &s.addr, 0, &s.z);
            compress(&zero, &s.addr, &s.addr, 0, &s.z);
        }
        if (i < first) continue;
        uint32_t col = start + i;
        const struct auth_block *prev = &row[(col ? col : a->lane_len) - 1];
        uint64_t j = fixed ? s.addr.w[i % 128] : prev->w[0];
        uint32_t j1 = (uint32_t)j, l = pass || slice ? (uint32_t)(j >> 32) % a->p : lane;
        /* In its own lane also this segment's blocks, but not `prev`. In
         * another lane not the newest block, when this one begins a segment. */
        uint32_t size = l == lane ? done + i - 1 : done - !i;
        uint64_t x = (uint64_t)j1 * j1 >> 32;
        uint32_t z = size - 1 - (uint32_t)(size * x >> 32);
        const struct auth_block *ref = &a->b[(size_t)l * a->lane_len + (oldest + (uint64_t)z) % a->lane_len];
        compress(prev, ref, &row[col], pass != 0, &s.z);
    }
    auth_wipe(&s, sizeof s);
}

void auth_i_argon2_finish(struct auth_i_argon2 *a, void *out) {
    struct auth_block last = { { 0 } };
    uint8_t bytes[1024];
    for (uint32_t lane = 0; lane < a->p; lane++)
        for (int i = 0; i < 128; i++) last.w[i] ^= a->b[(size_t)lane * a->lane_len + a->lane_len - 1].w[i];
    for (int i = 0; i < 1024; i++) bytes[i] = (uint8_t)(last.w[i / 8] >> 8 * (i % 8));
    long_hash(out, a->outlen, bytes, 1024);
    auth_wipe(bytes, sizeof bytes);
    auth_wipe(&last, sizeof last);
    auth_wipe(a->b, a->blocks * sizeof *a->b);
    auth_wipe(a, sizeof *a);
}

int auth_argon2id(const struct auth_argon2 *in, struct auth_block *mem, size_t nblocks, void *out, uint32_t outlen) {
    struct auth_i_argon2 a;
    int r = auth_i_argon2_start(&a, AUTH_I_ARGON2ID, in, mem, nblocks, outlen);
    if (r) return r;
    for (uint32_t pass = 0; pass < a.t; pass++)
        for (uint32_t slice = 0; slice < SLICES; slice++)
            for (uint32_t lane = 0; lane < a.p; lane++) auth_i_argon2_segment(&a, pass, slice, lane);
    auth_i_argon2_finish(&a, out);
    return AUTH_OK;
}
