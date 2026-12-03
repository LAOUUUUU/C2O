/* Host tests for the QR encoder (kernel/lib/qr.c). Our own code.
 *
 * Two outside oracles check every symbol when they are present:
 *  - QR_ORACLE (tools/qr-oracle.swift, macOS CoreImage's CIDetector)
 *    decodes it: text, version, ECC level and mask must come back;
 *  - QR_REF (tests/host/qr_ref.py, the `qrcode` Python package) draws the
 *    same segments at the same version, level and mask: every module must
 *    match.
 * Mask choice is checked against a separate, naive penalty scorer and
 * hand-scored patterns. Every version 1-40 at L and M is filled to its
 * exact capacity, rotating numeric, alphanumeric, byte and byte+numeric. */
/* popen, pclose: POSIX, hidden by glibc under -std=c11 without this. */
#define _POSIX_C_SOURCE 200809L
#include "check.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "qr.h"
#include "qr_golden.h"

#ifndef QR_ORACLE
#define QR_ORACLE "build/host/qr-oracle"
#endif
#ifndef QR_REF
#define QR_REF "tests/host/qr_ref.py"
#endif
#ifndef QR_TMP
#define QR_TMP "build/host/qr-tmp"
#endif

static struct qr_code q;

/* ---- a naive penalty scorer, written separately from qr.c's ---- */
static int at(const struct qr_code *c, int x, int y) { return qr_module(c, x, y); }

static long ref_penalty(const struct qr_code *c) {
    int n = c->size;
    long p1 = 0, p2 = 0, p3 = 0;
    for (int dir = 0; dir < 2; dir++)
        for (int a = 0; a < n; a++) {
            int b = 0;
            while (b < n) {
                int colour = dir ? at(c, a, b) : at(c, b, a), len = 0;
                while (b < n && (dir ? at(c, a, b) : at(c, b, a)) == colour) { len++; b++; }
                if (len >= 5) p1 += len - 2;
            }
            static const int pa[11] = { 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0 };
            static const int pb[11] = { 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1 };
            for (int s = 0; s + 11 <= n; s++) {
                int ma = 1, mb = 1;
                for (int k = 0; k < 11; k++) {
                    int v = dir ? at(c, a, s + k) : at(c, s + k, a);
                    if (v != pa[k]) ma = 0;
                    if (v != pb[k]) mb = 0;
                }
                p3 += 40 * (ma + mb);
            }
        }
    long dark = 0;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            dark += at(c, x, y);
            if (x < n - 1 && y < n - 1) {
                int s = at(c, x, y) + at(c, x + 1, y) + at(c, x, y + 1) + at(c, x + 1, y + 1);
                if (s == 0 || s == 4) p2 += 3;
            }
        }
    double pct = 100.0 * (double)dark / (double)(n * n), off = pct > 50 ? pct - 50 : 50 - pct;
    return p1 + p2 + p3 + 10 * (long)(off / 5.0);
}

static void set_mod(struct qr_code *c, int x, int y, int on) {
    int i = y * c->size + x;
    if (on) c->mod[i >> 3] |= (uint8_t)(1u << (i & 7));
    else c->mod[i >> 3] &= (uint8_t)~(1u << (i & 7));
}

static uint32_t rng = 12345;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static void penalty_tests(void) {
    static struct qr_code c;
    /* All light, 21x21: rule 1 = 42 lines x (3 + 16), rule 2 = 400 x 3,
     * rule 4 = 0% dark, 10 steps of 5% = 100. */
    memset(&c, 0, sizeof c);
    c.size = 21;
    CHECK(qr_penalty(&c) == 42 * 19 + 1200 + 100);
    CHECK(ref_penalty(&c) == 42 * 19 + 1200 + 100);
    /* A checkerboard scores nothing. */
    for (int y = 0; y < 21; y++)
        for (int x = 0; x < 21; x++) set_mod(&c, x, y, (x + y) % 2 == 0);
    CHECK(qr_penalty(&c) == 0);
    CHECK(ref_penalty(&c) == 0);
    /* 11x11, row 0 = 1011101 0000, the rest light (scored by hand):
     * rule 3: 40; rule 1: rows 10 x 9 + columns 5 x 8 + 6 x 9 = 184;
     * rule 2: 93 blocks = 279; rule 4: 5/121 dark = 45.9% off = 9 steps = 90. */
    memset(&c, 0, sizeof c);
    c.size = 11;
    static const int row0[11] = { 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0 };
    for (int x = 0; x < 11; x++) set_mod(&c, x, 0, row0[x]);
    CHECK(qr_penalty(&c) == 40 + 184 + 279 + 90);
    CHECK(ref_penalty(&c) == 40 + 184 + 279 + 90);
    /* The same pattern backwards and in a column. */
    memset(&c, 0, sizeof c);
    c.size = 11;
    for (int y = 0; y < 11; y++) set_mod(&c, 4, y, row0[10 - y]);
    CHECK(qr_penalty(&c) == ref_penalty(&c));
    /* Random matrices: the two scorers agree. */
    for (int t = 0; t < 400; t++) {
        memset(&c, 0, sizeof c);
        c.size = 11 + (int)(rnd() % 60);
        int density = (int)(rnd() % 100);
        for (int y = 0; y < c.size; y++)
            for (int x = 0; x < c.size; x++) set_mod(&c, x, y, (int)(rnd() % 100) < density);
        if (t % 3 == 0)   /* plant finder-like runs */
            for (int k = 0; k < 11; k++) set_mod(&c, k, c.size / 2, row0[k]);
        long a = qr_penalty(&c), b = ref_penalty(&c);
        CHECK(a == b);
        if (a != b) { fprintf(stderr, "  size %d: qr %ld ref %ld\n", c.size, a, b); break; }
    }
}

/* ---- cases for the oracles ---- */
#define MAX_CASES 200
#define MAX_TEXT 7200
struct tcase {
    int version, ecc, mask, nseg;
    struct qr_segment seg[2];
    char text[MAX_TEXT];    /* the segments' text, joined */
    char pre[32];
    uint8_t *mod;           /* our symbol */
    int size;
};
static struct tcase cases[MAX_CASES];
static int ncases;

static const char alnum_set[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
static const char url_prefix[] = "https://getc2o.com/panic#1.";

static void fill(char *buf, int mode, size_t n) {
    for (size_t i = 0; i < n; i++)
        buf[i] = mode == QR_MODE_NUMERIC ? (char)('0' + rnd() % 10)
               : mode == QR_MODE_ALNUM ? alnum_set[rnd() % 45]
               : (char)(0x21 + rnd() % 94);
}

/* Largest length of the last segment that fits version v at ecc. */
static size_t max_len(struct tcase *c, int v) {
    struct qr_segment *s = &c->seg[c->nseg - 1];
    size_t lo = 0, hi = MAX_TEXT - 40;
    long cap = qr_data_bits(v, (enum qr_ecc)c->ecc);
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        s->len = mid;
        long need = qr_segments_bits(c->seg, c->nseg, v);
        if (need >= 0 && need <= cap) lo = mid; else hi = mid - 1;
    }
    return lo;
}

static struct tcase *add_case(int v, int ecc, int kind, int mask, int frac) {
    if (ncases == MAX_CASES) { CHECK(!"too many cases"); exit(1); }
    struct tcase *c = &cases[ncases++];
    memset(c, 0, sizeof *c);
    c->version = v;
    c->ecc = ecc;
    char *body = c->text;
    struct qr_segment prefix = { QR_MODE_BYTE, url_prefix, strlen(url_prefix) };
    if (kind == 3 && qr_segments_bits(&prefix, 1, v) + 4 + 14 > qr_data_bits(v, (enum qr_ecc)ecc))
        kind = 0;        /* the URL alone needs more than this version holds */
    if (kind == 3) {     /* the panic URL's shape: byte prefix + numeric data */
        memcpy(c->pre, url_prefix, sizeof url_prefix);
        c->seg[0] = (struct qr_segment){ QR_MODE_BYTE, c->pre, strlen(url_prefix) };
        c->nseg = 2;
        memcpy(c->text, url_prefix, strlen(url_prefix));
        body = c->text + strlen(url_prefix);
        kind = 0;
    } else {
        c->nseg = 1;
    }
    int mode = kind == 0 ? QR_MODE_NUMERIC : kind == 1 ? QR_MODE_ALNUM : QR_MODE_BYTE;
    fill(body, mode, MAX_TEXT - 40);
    c->seg[c->nseg - 1] = (struct qr_segment){ (enum qr_mode)mode, body, 0 };
    size_t n = max_len(c, v);
    int lowest = 1;
    if (frac < 100) {          /* part full, forced to v: pad bytes and the terminator */
        n = n * (size_t)frac / 100;
        lowest = v;
    } else {
        /* Exactly full: one more character needs the next version. */
        c->seg[c->nseg - 1].len = n + 1;
        CHECK(qr_encode(&q, c->seg, c->nseg, (enum qr_ecc)ecc, v, v, -1) == -1);
        if (v < 40) {
            CHECK(qr_encode(&q, c->seg, c->nseg, (enum qr_ecc)ecc, 1, 40, -1) == 0);
            CHECK(q.version == v + 1);
        }
    }
    c->seg[c->nseg - 1].len = n;
    body[n] = 0;

    CHECK(qr_encode(&q, c->seg, c->nseg, (enum qr_ecc)ecc, lowest, 40, mask) == 0);
    CHECK(q.version == v);
    CHECK(q.size == QR_SIZE(v));
    if (mask >= 0) CHECK(q.mask == mask);
    c->mask = q.mask;
    c->size = q.size;
    c->mod = malloc(sizeof q.mod);
    memcpy(c->mod, q.mod, sizeof q.mod);

    if (mask < 0) {
        /* The chosen mask has the lowest penalty, the lowest number on a tie,
         * and both scorers agree on every mask. */
        static struct qr_code m;
        long best = -1;
        int arg = -1;
        for (int k = 0; k < 8; k++) {
            CHECK(qr_encode(&m, c->seg, c->nseg, (enum qr_ecc)ecc, v, v, k) == 0);
            long p = qr_penalty(&m);
            CHECK(p == ref_penalty(&m));
            if (best < 0 || p < best) { best = p; arg = k; }
        }
        CHECK(arg == c->mask);
    }
    return c;
}

static void write_matrix(const char *path, const uint8_t *mod, int size) {
    FILE *f = fopen(path, "w");
    if (!f) { CHECK(!"can't write a matrix file"); return; }
    struct qr_code tmp;
    tmp.size = size;
    memcpy(tmp.mod, mod, sizeof tmp.mod);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) fputc(qr_module(&tmp, x, y) ? '#' : '.', f);
        fputc('\n', f);
    }
    fclose(f);
}

static void run_decoder(void) {
    if (access(QR_ORACLE, X_OK) != 0) {
        printf("test_qr: decoder oracle %s missing: decode checks skipped (macOS only)\n", QR_ORACLE);
        return;
    }
    mkdir(QR_TMP, 0755);
    char *cmd = malloc(64 * 1024);
    int len = snprintf(cmd, 64 * 1024, "%s matrix", QR_ORACLE);
    for (int i = 0; i < ncases; i++) {
        char path[256];
        snprintf(path, sizeof path, "%s/case%03d.txt", QR_TMP, i);
        write_matrix(path, cases[i].mod, cases[i].size);
        len += snprintf(cmd + len, (size_t)(64 * 1024 - len), " %s", path);
    }
    FILE *p = popen(cmd, "r");
    free(cmd);
    if (!p) { CHECK(!"can't run the oracle"); return; }
    static char line[MAX_TEXT + 256];
    int i = 0, decoded = 0;
    while (fgets(line, sizeof line, p) && i < ncases) {
        struct tcase *c = &cases[i++];
        line[strcspn(line, "\n")] = 0;
        int v = 0, mask = -1;
        char ecc = '?';
        char *text = strstr(line, " text=");
        int ok = !strncmp(line, "ok ", 3) && text &&
                 sscanf(line, "ok v=%d ecc=%c mask=%d", &v, &ecc, &mask) == 3;
        CHECK(ok);
        if (!ok) { fprintf(stderr, "  case %d (v%d): %s\n", i - 1, c->version, line); continue; }
        text += 6;
        CHECK(v == c->version);
        CHECK(ecc == (c->ecc == QR_ECC_L ? 'L' : 'M'));
        CHECK(mask == c->mask);
        CHECK(strcmp(text, c->text) == 0);
        if (v != c->version || mask != c->mask || strcmp(text, c->text))
            fprintf(stderr, "  case %d: v%d/%d mask %d/%d\n", i - 1, v, c->version, mask, c->mask);
        decoded++;
    }
    CHECK(pclose(p) == 0);
    CHECK(i == ncases);
    printf("test_qr: CoreImage decoded %d of %d symbols\n", decoded, ncases);
}

static void hex(FILE *f, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) fprintf(f, "%02x", (unsigned char)s[i]);
}

static void run_reference(void) {
    char jobs[256], out[256];
    snprintf(jobs, sizeof jobs, "%s/jobs.txt", QR_TMP);
    snprintf(out, sizeof out, "%s/ref.txt", QR_TMP);
    mkdir(QR_TMP, 0755);
    FILE *f = fopen(jobs, "w");
    if (!f) { CHECK(!"can't write jobs"); return; }
    for (int i = 0; i < ncases; i++) {
        struct tcase *c = &cases[i];
        fprintf(f, "%d %c %d", c->version, c->ecc == QR_ECC_L ? 'L' : 'M', c->mask);
        for (int s = 0; s < c->nseg; s++) {
            int m = c->seg[s].mode;
            fprintf(f, " %c:", m == QR_MODE_NUMERIC ? 'n' : m == QR_MODE_ALNUM ? 'a' : 'b');
            hex(f, c->seg[s].data, c->seg[s].len);
        }
        fputc('\n', f);
    }
    fclose(f);
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "python3 -I %s < %s > %s", QR_REF, jobs, out);
    int st = system(cmd);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 3) {
        printf("test_qr: Python qrcode package missing: reference matrices skipped\n");
        return;
    }
    CHECK(st == 0);
    FILE *r = fopen(out, "r");
    if (!r) { CHECK(!"no reference output"); return; }
    static char line[512];
    struct qr_code tmp;
    int same = 0;
    for (int i = 0; i < ncases; i++) {
        struct tcase *c = &cases[i];
        tmp.size = c->size;
        memcpy(tmp.mod, c->mod, sizeof tmp.mod);
        int diff = 0;
        for (int y = 0; y < c->size; y++) {
            if (!fgets(line, sizeof line, r)) { diff = 1; break; }
            for (int x = 0; x < c->size; x++)
                if ((line[x] == '#') != qr_module(&tmp, x, y)) diff++;
        }
        if (!fgets(line, sizeof line, r)) diff = 1;   /* the blank line */
        CHECK(diff == 0);
        if (diff) fprintf(stderr, "  case %d (v%d %c mask %d): %d modules differ\n", i, c->version,
                          c->ecc ? 'M' : 'L', c->mask, diff);
        else same++;
    }
    fclose(r);
    printf("test_qr: %d of %d symbols match the reference module for module\n", same, ncases);
}

static void argument_tests(void) {
    struct qr_segment s = { QR_MODE_ALNUM, "hello", 5 };            /* lower case */
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 40, -1) == -1);
    s = (struct qr_segment){ QR_MODE_NUMERIC, "12a4", 4 };
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 40, -1) == -1);
    s = (struct qr_segment){ QR_MODE_NUMERIC, "1234", 4 };
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 40, 8) == -1);
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 40, -2) == -1);
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 5, 4, -1) == -1);
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 0, 4, -1) == -1);
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 41, -1) == -1);
    CHECK(qr_encode(&q, &s, 1, (enum qr_ecc)2, 1, 40, -1) == -1);
    CHECK(qr_encode(&q, &s, -1, QR_ECC_L, 1, 40, -1) == -1);
    CHECK(qr_encode(0, &s, 1, QR_ECC_L, 1, 40, -1) == -1);
    s = (struct qr_segment){ QR_MODE_BYTE, 0, 3 };
    CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 40, -1) == -1);
    CHECK(qr_encode(&q, 0, 0, QR_ECC_L, 1, 40, -1) == 0);          /* empty is fine */
    CHECK(q.version == 1);

    /* Bit counts from the standard's worked examples. */
    s = (struct qr_segment){ QR_MODE_NUMERIC, "01234567", 8 };
    CHECK(qr_segments_bits(&s, 1, 1) == 41);
    s = (struct qr_segment){ QR_MODE_ALNUM, "AC-42", 5 };
    CHECK(qr_segments_bits(&s, 1, 1) == 41);
    s = (struct qr_segment){ QR_MODE_BYTE, "abc", 3 };
    CHECK(qr_segments_bits(&s, 1, 9) == 36);
    CHECK(qr_segments_bits(&s, 1, 10) == 44);
    s = (struct qr_segment){ QR_MODE_NUMERIC, "0", 1 };
    CHECK(qr_segments_bits(&s, 1, 26) == 4 + 12 + 4);
    CHECK(qr_segments_bits(&s, 1, 27) == 4 + 14 + 4);
    s = (struct qr_segment){ QR_MODE_ALNUM, "A", 1 };
    CHECK(qr_segments_bits(&s, 1, 9) == 4 + 9 + 6);
    CHECK(qr_segments_bits(&s, 1, 10) == 4 + 11 + 6);
    /* The count field's limit: 1023 digits fit version 1's field, 1024 not. */
    static char digits[1100];
    memset(digits, '7', sizeof digits);
    s = (struct qr_segment){ QR_MODE_NUMERIC, digits, 1023 };
    CHECK(qr_segments_bits(&s, 1, 1) > 0);
    s.len = 1024;
    CHECK(qr_segments_bits(&s, 1, 1) == -1);
    CHECK(qr_segments_bits(&s, 1, 0) == -1);
    CHECK(qr_segments_bits(&s, 1, 41) == -1);

    /* Data capacity facts: version 1 holds 19 (L) / 16 (M) data codewords,
     * version 40 2956 / 2334. */
    CHECK(qr_data_bits(1, QR_ECC_L) == 19 * 8);
    CHECK(qr_data_bits(1, QR_ECC_M) == 16 * 8);
    CHECK(qr_data_bits(40, QR_ECC_L) == 2956 * 8);
    CHECK(qr_data_bits(40, QR_ECC_M) == 2334 * 8);
    CHECK(qr_data_bits(0, QR_ECC_L) == -1);
    CHECK(qr_data_bits(41, QR_ECC_M) == -1);
    for (int v = 2; v <= 40; v++) {
        CHECK(qr_data_bits(v, QR_ECC_L) > qr_data_bits(v - 1, QR_ECC_L));
        CHECK(qr_data_bits(v, QR_ECC_M) > qr_data_bits(v - 1, QR_ECC_M));
        CHECK(qr_data_bits(v, QR_ECC_M) < qr_data_bits(v, QR_ECC_L));
    }
}

/* Known answers from an outside encoder (qr_golden.h): always run. */
static void golden_tests(void) {
    for (size_t g = 0; g < sizeof qr_golden / sizeof qr_golden[0]; g++) {
        const struct qr_golden *k = &qr_golden[g];
        struct qr_segment s = { (enum qr_mode)k->mode, k->data, strlen(k->data) };
        CHECK(qr_encode(&q, &s, 1, (enum qr_ecc)k->ecc, k->version, k->version, -1) == 0);
        CHECK(q.version == k->version && q.mask == k->mask);
        int stride = (q.size + 7) / 8, bad = 0;
        CHECK((int)strlen(k->rows) == 2 * stride * q.size);
        for (int y = 0; y < q.size; y++)
            for (int x = 0; x < q.size; x++) {
                unsigned byte;
                sscanf(k->rows + 2 * (y * stride + x / 8), "%2x", &byte);
                bad += (int)((byte >> (7 - x % 8)) & 1) != qr_module(&q, x, y);
            }
        CHECK(bad == 0);
        if (bad) fprintf(stderr, "  golden %zu: %d modules differ\n", g, bad);
    }
}

/* Two masks tied for the lowest penalty (found by search): the lower
 * number must win. */
static void tie_tests(void) {
    static const struct { const char *digits; int a, b; } t[] = {
        { "188", 0, 3 }, { "568151", 4, 7 }, { "288499392506", 3, 6 },
    };
    for (int i = 0; i < 3; i++) {
        struct qr_segment s = { QR_MODE_NUMERIC, t[i].digits, strlen(t[i].digits) };
        long p[8], best = -1;
        for (int k = 0; k < 8; k++) {
            CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 1, k) == 0);
            p[k] = qr_penalty(&q);
            if (best < 0 || p[k] < best) best = p[k];
        }
        CHECK(p[t[i].a] == best && p[t[i].b] == best);
        CHECK(qr_encode(&q, &s, 1, QR_ECC_L, 1, 1, -1) == 0);
        CHECK(q.mask == t[i].a);
    }
}

int main(void) {
    argument_tests();
    penalty_tests();
    golden_tests();
    tie_tests();

    /* Every version at L and M, each exactly full, the mask chosen. */
    for (int v = 1; v <= 40; v++)
        for (int e = 0; e < 2; e++) add_case(v, e, (v + e) % 4, -1, 100);
    /* Every mask forced, at small and large versions. */
    for (int k = 0; k < 8; k++) {
        add_case(k + 1, k % 2, k % 4, k, 100);
        add_case(33 + k, (k + 1) % 2, (k + 2) % 4, k, 100);
    }
    /* Part full (pad bytes 0xEC 0x11 and a whole terminator), some nearly
     * full (a terminator cut short), some empty. */
    static const int part_v[] = { 1, 2, 5, 7, 10, 14, 21, 27, 33, 40 };
    for (int i = 0; i < 10; i++)
        for (int e = 0; e < 2; e++) {
            add_case(part_v[i], e, (i + e) % 4, -1, (i * 37 + e * 11) % 90);
            add_case(part_v[i], e, (i + e + 1) % 4, -1, 99);
        }

    /* Deterministic: the same input gives the same symbol after other work. */
    struct tcase *first = &cases[0];
    CHECK(qr_encode(&q, first->seg, first->nseg, (enum qr_ecc)first->ecc, 1, 40, -1) == 0);
    CHECK(memcmp(q.mod, first->mod, sizeof q.mod) == 0);

    int seen[8] = { 0 };
    for (int i = 0; i < ncases; i++) seen[cases[i].mask] = 1;
    for (int k = 0; k < 8; k++) CHECK(seen[k]);

    run_reference();
    run_decoder();
    for (int i = 0; i < ncases; i++) free(cases[i].mod);
    CHECK_DONE("test_qr");
}
