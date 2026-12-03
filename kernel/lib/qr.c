/* QR code encoder: model 2, versions 1-40, ECC L and M, numeric,
 * alphanumeric and byte segments, all 8 masks scored by the four penalty
 * rules. Our own code, written from the public descriptions of ISO/IEC
 * 18004 listed in research/panic-qr/RESEARCH.md (layout, Reed-Solomon over
 * GF(256) with x^8+x^4+x^3+x^2+1, BCH format and version information, the
 * block tables).
 *
 * Panic-safe by construction: no heap, no locks, no library calls beyond
 * memset/memcpy, scratch buffers static (one caller at a time), every
 * stack frame small. Output depends only on the input. */
#include "qr.h"
#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

/* Error correction codewords per block and number of blocks, by version
 * (index 1-40), for L and M (the standard's table). */
static const uint8_t ec_per_block[2][41] = {
    { 0, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
      28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
    { 0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
      26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28 },
};
static const uint8_t num_blocks[2][41] = {
    { 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8,
      8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25 },
    { 0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
      17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49 },
};

#define MAX_CODEWORDS 3706          /* version 40: (177*177 - function modules) / 8 */
#define MAX_EC 30
#define BITMAP_BYTES ((QR_MAX_SIZE * QR_MAX_SIZE + 7) / 8)

static uint8_t data_cw[MAX_CODEWORDS];     /* the bit stream, then data codewords */
static uint8_t all_cw[MAX_CODEWORDS];      /* interleaved data + EC codewords */
static uint8_t func[BITMAP_BYTES];         /* 1 = function pattern module */
static uint8_t base[BITMAP_BYTES];         /* unmasked symbol, before format bits */

/* ---- bitmaps ---- */
static inline int bit_get(const uint8_t *m, int size, int x, int y) {
    int i = y * size + x;
    return (m[i >> 3] >> (i & 7)) & 1;
}
static inline void bit_set(uint8_t *m, int size, int x, int y, int on) {
    int i = y * size + x;
    if (on) m[i >> 3] |= (uint8_t)(1u << (i & 7));
    else m[i >> 3] &= (uint8_t)~(1u << (i & 7));
}

int qr_module(const struct qr_code *q, int x, int y) {
    if (x < 0 || y < 0 || x >= q->size || y >= q->size) return 0;
    return bit_get(q->mod, q->size, x, y);
}

/* A function module: drawn in m and marked in func. */
static void fset(uint8_t *m, int size, int x, int y, int on) {
    bit_set(m, size, x, y, on);
    bit_set(func, size, x, y, 1);
}

/* ---- function patterns ---- */
static int align_count(int v) { return v == 1 ? 0 : v / 7 + 2; }

/* Centre coordinates of the alignment patterns along one axis: 6, then
 * evenly spaced (even steps) back from size-7. */
static int align_pos(int v, int *pos) {
    int n = align_count(v);
    if (!n) return 0;
    int size = QR_SIZE(v);
    int step = v == 32 ? 26 : (v * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
    pos[0] = 6;
    for (int i = n - 1, p = size - 7; i >= 1; i--, p -= step) pos[i] = p;
    return n;
}

static void finder(uint8_t *m, int size, int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++)
        for (int dx = -4; dx <= 4; dx++) {
            int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= size || y >= size) continue;
            int d = dx < 0 ? -dx : dx, e = dy < 0 ? -dy : dy, r = d > e ? d : e;
            fset(m, size, x, y, r != 2 && r != 4);   /* rings: dark 0,1,3; light 2; separator 4 */
        }
}

static uint32_t format_bits(enum qr_ecc ecc, int mask) {
    uint32_t data = (uint32_t)((ecc == QR_ECC_L ? 1 : 0) << 3 | mask);   /* L = 01, M = 00 */
    uint32_t rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return ((data << 10) | (rem & 0x3ff)) ^ 0x5412;
}

static void draw_format(uint8_t *m, int size, enum qr_ecc ecc, int mask) {
    uint32_t b = format_bits(ecc, mask);
#define FB(i) ((int)((b >> (i)) & 1))
    /* Around the top-left finder. */
    for (int i = 0; i <= 5; i++) fset(m, size, 8, i, FB(i));
    fset(m, size, 8, 7, FB(6));
    fset(m, size, 8, 8, FB(7));
    fset(m, size, 7, 8, FB(8));
    for (int i = 9; i < 15; i++) fset(m, size, 14 - i, 8, FB(i));
    /* The copy: under the top-right finder and beside the bottom-left one. */
    for (int i = 0; i < 8; i++) fset(m, size, size - 1 - i, 8, FB(i));
    for (int i = 8; i < 15; i++) fset(m, size, 8, size - 15 + i, FB(i));
    fset(m, size, 8, size - 8, 1);       /* the dark module */
#undef FB
}

static void draw_version(uint8_t *m, int size, int v) {
    if (v < 7) return;
    uint32_t rem = (uint32_t)v;
    for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1f25);
    uint32_t b = (uint32_t)v << 12 | (rem & 0xfff);
    for (int i = 0; i < 18; i++) {
        int on = (int)((b >> i) & 1), a = size - 11 + i % 3, c = i / 3;
        fset(m, size, a, c, on);
        fset(m, size, c, a, on);
    }
}

/* Everything but the data and the format bits (those are reserved here). */
static void draw_function(uint8_t *m, int v, enum qr_ecc ecc) {
    int size = QR_SIZE(v);
    memset(func, 0, BITMAP_BYTES);
    memset(m, 0, BITMAP_BYTES);
    for (int i = 0; i < size; i++) {           /* timing patterns */
        fset(m, size, 6, i, i % 2 == 0);
        fset(m, size, i, 6, i % 2 == 0);
    }
    finder(m, size, 3, 3);
    finder(m, size, size - 4, 3);
    finder(m, size, 3, size - 4);
    int pos[7], n = align_pos(v, pos);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            if ((i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0)) continue;
            for (int dy = -2; dy <= 2; dy++)
                for (int dx = -2; dx <= 2; dx++) {
                    int d = dx < 0 ? -dx : dx, e = dy < 0 ? -dy : dy;
                    fset(m, size, pos[i] + dx, pos[j] + dy, (d > e ? d : e) != 1);
                }
        }
    draw_format(m, size, ecc, 0);              /* reserves the cells; redrawn per mask */
    draw_version(m, size, v);
}

/* Codewords a version holds: its non-function modules / 8. Computed by
 * drawing the function patterns, so the tables can't disagree with the
 * layout. Cached: 40 small numbers. */
static int raw_codewords(int v) {
    static uint16_t cache[41];
    if (!cache[v]) {
        draw_function(base, v, QR_ECC_L);
        int size = QR_SIZE(v), n = 0;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) n += !bit_get(func, size, x, y);
        cache[v] = (uint16_t)(n / 8);
    }
    return cache[v];
}

long qr_data_bits(int v, enum qr_ecc ecc) {
    if (v < QR_MIN_VERSION || v > QR_MAX_VERSION || (ecc != QR_ECC_L && ecc != QR_ECC_M)) return -1;
    return 8L * (raw_codewords(v) - ec_per_block[ecc][v] * num_blocks[ecc][v]);
}

/* ---- segments ---- */
static int alnum_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    static const char extra[] = " $%*+-./:";
    for (int i = 0; extra[i]; i++)
        if (c == extra[i]) return 36 + i;
    return -1;
}

static int count_bits(enum qr_mode mode, int v) {
    int k = v <= 9 ? 0 : v <= 26 ? 1 : 2;
    static const uint8_t num[3] = { 10, 12, 14 }, aln[3] = { 9, 11, 13 }, byt[3] = { 8, 16, 16 };
    return mode == QR_MODE_NUMERIC ? num[k] : mode == QR_MODE_ALNUM ? aln[k] : byt[k];
}

static long seg_bits(const struct qr_segment *s, int v) {
    size_t n = s->len;
    if (n && !s->data) return -1;
    if (n >= (size_t)1 << count_bits(s->mode, v)) return -1;
    long bits = 4 + count_bits(s->mode, v);
    switch (s->mode) {
    case QR_MODE_NUMERIC:
        for (size_t i = 0; i < n; i++)
            if (s->data[i] < '0' || s->data[i] > '9') return -1;
        return bits + (long)(n / 3) * 10 + (n % 3 == 2 ? 7 : n % 3 == 1 ? 4 : 0);
    case QR_MODE_ALNUM:
        for (size_t i = 0; i < n; i++)
            if (alnum_value(s->data[i]) < 0) return -1;
        return bits + (long)(n / 2) * 11 + (n % 2 ? 6 : 0);
    case QR_MODE_BYTE:
        return bits + (long)n * 8;
    }
    return -1;
}

long qr_segments_bits(const struct qr_segment *segs, int nsegs, int v) {
    if (v < QR_MIN_VERSION || v > QR_MAX_VERSION || nsegs < 0 || (nsegs && !segs)) return -1;
    long total = 0;
    for (int i = 0; i < nsegs; i++) {
        long b = seg_bits(&segs[i], v);
        if (b < 0) return -1;
        total += b;
    }
    return total;
}

/* Big-endian bit writer into data_cw. */
static long bitpos;
static void put(uint32_t val, int nbits) {
    for (int i = nbits - 1; i >= 0; i--) {
        if ((val >> i) & 1) data_cw[bitpos >> 3] |= (uint8_t)(0x80 >> (bitpos & 7));
        bitpos++;
    }
}

static void write_segments(const struct qr_segment *segs, int nsegs, int v, long capacity) {
    memset(data_cw, 0, sizeof data_cw);
    bitpos = 0;
    for (int s = 0; s < nsegs; s++) {
        const struct qr_segment *g = &segs[s];
        size_t n = g->len;
        put((uint32_t)g->mode, 4);
        put((uint32_t)n, count_bits(g->mode, v));
        size_t i = 0;
        switch (g->mode) {
        case QR_MODE_NUMERIC:
            for (; i + 3 <= n; i += 3)
                put((uint32_t)((g->data[i] - '0') * 100 + (g->data[i + 1] - '0') * 10 + (g->data[i + 2] - '0')), 10);
            if (n - i == 2) put((uint32_t)((g->data[i] - '0') * 10 + (g->data[i + 1] - '0')), 7);
            else if (n - i == 1) put((uint32_t)(g->data[i] - '0'), 4);
            break;
        case QR_MODE_ALNUM:
            for (; i + 2 <= n; i += 2)
                put((uint32_t)(alnum_value(g->data[i]) * 45 + alnum_value(g->data[i + 1])), 11);
            if (n - i == 1) put((uint32_t)alnum_value(g->data[i]), 6);
            break;
        case QR_MODE_BYTE:
            for (; i < n; i++) put((uint8_t)g->data[i], 8);
            break;
        }
    }
    long term = capacity - bitpos < 4 ? capacity - bitpos : 4;   /* terminator */
    put(0, (int)term);
    if (bitpos & 7) put(0, 8 - (int)(bitpos & 7));
    for (int pad = 0xec; bitpos < capacity; pad ^= 0xec ^ 0x11) put((uint32_t)pad, 8);
}

/* ---- Reed-Solomon over GF(256), x^8 + x^4 + x^3 + x^2 + 1 ---- */
static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        b >>= 1;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1d : 0));
    }
    return r;
}

/* The generator polynomial: (x - a^0)(x - a^1)...(x - a^(n-1)), leading
 * coefficient 1 dropped, highest power first. */
static void rs_generator(int n, uint8_t *g) {
    memset(g, 0, (size_t)n);
    g[n - 1] = 1;                     /* start from the constant 1 */
    uint8_t root = 1;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            g[j] = gf_mul(g[j], root);
            if (j + 1 < n) g[j] ^= g[j + 1];
        }
        root = gf_mul(root, 2);
    }
}

static void rs_remainder(const uint8_t *data, int len, const uint8_t *g, int n, uint8_t *out) {
    memset(out, 0, (size_t)n);
    for (int i = 0; i < len; i++) {
        uint8_t f = data[i] ^ out[0];
        memmove(out, out + 1, (size_t)(n - 1));
        out[n - 1] = 0;
        for (int j = 0; j < n; j++) out[j] ^= gf_mul(g[j], f);
    }
}

/* Split data_cw into blocks, add EC to each, interleave into all_cw. */
static int interleave(int v, enum qr_ecc ecc) {
    int raw = raw_codewords(v), nb = num_blocks[ecc][v], ec = ec_per_block[ecc][v];
    int short_len = raw / nb - ec, nshort = nb - raw % nb;   /* data bytes in a short block */
    int data_total = raw - ec * nb;
    uint8_t g[MAX_EC], rem[MAX_EC];
    rs_generator(ec, g);
    for (int b = 0, off = 0; b < nb; b++) {
        int len = short_len + (b >= nshort);
        rs_remainder(data_cw + off, len, g, ec, rem);
        for (int i = 0; i < len; i++) {
            int at = i < short_len ? i * nb + b : short_len * nb + (b - nshort);
            all_cw[at] = data_cw[off + i];
        }
        for (int i = 0; i < ec; i++) all_cw[data_total + i * nb + b] = rem[i];
        off += len;
    }
    return raw;
}

/* Data codewords in the two-column zigzag, right to left, skipping the
 * vertical timing column. Leftover (remainder) modules stay light. */
static void place_data(uint8_t *m, int size, int ncw) {
    long i = 0, nbits = (long)ncw * 8;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        int upward = ((right + 1) & 2) == 0;
        for (int k = 0; k < size; k++) {
            int y = upward ? size - 1 - k : k;
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                if (bit_get(func, size, x, y)) continue;
                int on = i < nbits && ((all_cw[i >> 3] >> (7 - (i & 7))) & 1);
                bit_set(m, size, x, y, on);
                i++;
            }
        }
    }
}

static int mask_bit(int mask, int x, int y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (y / 2 + x / 3) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void apply_mask(uint8_t *m, int size, int mask) {
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            if (!bit_get(func, size, x, y) && mask_bit(mask, x, y))
                bit_set(m, size, x, y, !bit_get(m, size, x, y));
}

/* ---- penalty ---- */
/* Rules 1 and 3 along one line (a row when horiz, else a column). */
static long line_penalty(const struct qr_code *q, int line, int horiz) {
    int size = q->size;
    long p = 0;
    int run = 0, prev = -1;
    uint32_t window = 0;       /* the last 11 modules, newest in bit 0 */
    for (int k = 0; k < size; k++) {
        int c = horiz ? qr_module(q, k, line) : qr_module(q, line, k);
        if (c == prev) {
            run++;
        } else {
            if (run >= 5) p += 3 + (run - 5);
            run = 1;
            prev = c;
        }
        window = ((window << 1) | (uint32_t)c) & 0x7ff;
        if (k >= 10 && (window == 0x5d0 || window == 0x05d)) p += 40;   /* 10111010000, 00001011101 */
    }
    if (run >= 5) p += 3 + (run - 5);
    return p;
}

long qr_penalty(const struct qr_code *q) {
    int size = q->size;
    long p = 0, dark = 0;
    for (int i = 0; i < size; i++) p += line_penalty(q, i, 1) + line_penalty(q, i, 0);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int c = qr_module(q, x, y);
            dark += c;
            if (x + 1 < size && y + 1 < size && c == qr_module(q, x + 1, y) && c == qr_module(q, x, y + 1) &&
                c == qr_module(q, x + 1, y + 1))
                p += 3;
        }
    long total = (long)size * size, dev = dark * 20 - total * 10;
    if (dev < 0) dev = -dev;
    return p + 10 * (dev / total);
}

/* ---- the whole symbol ---- */
static void finish(struct qr_code *q, int mask) {
    memcpy(q->mod, base, BITMAP_BYTES);
    apply_mask(q->mod, q->size, mask);
    draw_format(q->mod, q->size, q->ecc, mask);
    q->mask = mask;
}

int qr_encode(struct qr_code *q, const struct qr_segment *segs, int nsegs, enum qr_ecc ecc,
              int min_version, int max_version, int mask) {
    if (!q || (ecc != QR_ECC_L && ecc != QR_ECC_M) || mask < -1 || mask > 7 ||
        min_version < QR_MIN_VERSION || max_version > QR_MAX_VERSION || min_version > max_version)
        return -1;
    int v = min_version;
    long cap = 0;
    for (; v <= max_version; v++) {
        long need = qr_segments_bits(segs, nsegs, v);
        cap = qr_data_bits(v, ecc);
        if (need >= 0 && need <= cap) break;
    }
    if (v > max_version) return -1;

    write_segments(segs, nsegs, v, cap);
    int ncw = interleave(v, ecc);
    q->version = v;
    q->size = QR_SIZE(v);
    q->ecc = ecc;
    draw_function(base, v, ecc);
    place_data(base, q->size, ncw);

    if (mask < 0) {
        long best = -1;
        for (int k = 0; k < 8; k++) {
            finish(q, k);
            long p = qr_penalty(q);
            if (best < 0 || p < best) { best = p; mask = k; }
        }
    }
    finish(q, mask);
    return 0;
}
