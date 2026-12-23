/* Random bytes and random code points through the decoder, the cluster
 * walker, the line breaker and the bidirectional algorithm, with fixed
 * seeds.
 *
 * The walker keeps state and starts afresh at every boundary, so it is
 * compared with a slow reading of GB1 to GB999 that always looks back to
 * the start of the text. Line breaks must not depend on anything across a
 * mandatory break.
 *
 * For bidi: the runs of any line are compared with a plain per-character
 * reading of L1 and L2, the quick left-to-right answer with the full one,
 * and every array the caller gives has guard bytes behind it. */
#include <string.h>
#include <unistd.h>
#include "bidi.h"
#include "ucd_test.h"

static uint64_t seed = 0x2545F4914F6CDD1Dull;
static uint32_t rnd(uint32_t n) {
    seed ^= seed >> 12; seed ^= seed << 25; seed ^= seed >> 27;
    return (uint32_t)((seed * 0x2545F4914F6CDD1Dull) >> 32) % n;
}

/* Two code points of every distinct set of properties. */
static uint32_t pool[1024];
static uint32_t npool;
static void fill_pool(void) {
    static uint32_t props[512], seen[512];
    uint32_t n = 0;
    for (uint32_t c = 0; c <= 0x10FFFF; c++) {
        if (c >= 0xD800 && c <= 0xDFFF) continue;
        uint32_t p = txt_ucd_props(c), i = 0;
        while (i < n && props[i] != p) i++;
        if (i == n) { CHECK(n < 512); if (n >= 512) return; props[n++] = p; }
        if (seen[i] < 2) { seen[i]++; pool[npool++] = c; }
    }
}

/* ---- the slow reading of UAX #29 ---- */
static uint32_t P[256];
static int slow_boundary(int i) { /* between code points i-1 and i */
    enum txt_gcb a = txt_p_gcb(P[i - 1]), b = txt_p_gcb(P[i]);
    int j;
    if (a == TXT_GCB_CR && b == TXT_GCB_LF) return 0;
    if (a == TXT_GCB_CONTROL || a == TXT_GCB_CR || a == TXT_GCB_LF) return 1;
    if (b == TXT_GCB_CONTROL || b == TXT_GCB_CR || b == TXT_GCB_LF) return 1;
    if (a == TXT_GCB_L && (b == TXT_GCB_L || b == TXT_GCB_V || b == TXT_GCB_LV || b == TXT_GCB_LVT)) return 0;
    if ((a == TXT_GCB_LV || a == TXT_GCB_V) && (b == TXT_GCB_V || b == TXT_GCB_T)) return 0;
    if ((a == TXT_GCB_LVT || a == TXT_GCB_T) && b == TXT_GCB_T) return 0;
    if (b == TXT_GCB_EXTEND || b == TXT_GCB_ZWJ || b == TXT_GCB_SPACINGMARK || a == TXT_GCB_PREPEND) return 0;
    if (txt_p_incb(P[i]) == TXT_INCB_CONSONANT) {
        for (j = i - 1; j >= 0 && txt_p_incb(P[j]) == TXT_INCB_EXTEND; j--) {}
        if (j >= 0 && txt_p_incb(P[j]) == TXT_INCB_LINKER) return 0;
    }
    if (a == TXT_GCB_ZWJ && (P[i] & TXT_P_EXTPICT)) {
        for (j = i - 2; j >= 0 && txt_p_gcb(P[j]) == TXT_GCB_EXTEND && !(P[j] & TXT_P_EXTPICT); j--) {}
        if (j >= 0 && (P[j] & TXT_P_EXTPICT)) return 0;
    }
    if (a == TXT_GCB_RI && b == TXT_GCB_RI) {
        int count = 0;
        for (j = i - 1; j >= 0 && txt_p_gcb(P[j]) == TXT_GCB_RI; j--) count++;
        if (count % 2) return 0;
    }
    return 1;
}

/* ---- checks on any text ---- */
static void check_text(const char *src, size_t len) {
    char *text = malloc(len ? len : 1);
    uint8_t *brk = malloc(len + 1), *sub = malloc(len + 1);
    if (len) memcpy(text, src, len);

    /* the decoder always advances; remember the code points */
    size_t off[257], n = 0;
    for (size_t at = 0; at < len;) {
        uint32_t cp;
        size_t next = txt_utf8_next(text, len, at, &cp);
        CHECK(next > at && next <= len && next - at <= 4);
        CHECK(cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF));
        off[n] = at;
        P[n++] = txt_ucd_props(cp);
        at = next;
    }
    off[n] = len;

    /* clusters: ascending, and the same as the slow reading */
    size_t i = 0;
    for (size_t at = 0; at < len;) {
        size_t next = txt_next_grapheme(text, len, at);
        CHECK(next > at && next <= len);
        if (next <= at) break;
        for (i++; i < n && !slow_boundary((int)i); i++) {}
        CHECK_EQ(next, off[i]);
        if (next != off[i]) break;
        at = next;
    }

    /* line breaks: only between code points; mandatory exactly after a
     * hard break; nothing carries across one */
    memset(brk, 0xAA, len + 1);
    txt_linebreaks(text, len, brk);
    CHECK_EQ(brk[len], TXT_BREAK_MUST);
    if (len) CHECK_EQ(brk[0], TXT_BREAK_NONE);
    for (size_t k = 1, c = 1; k < len; k++) {
        CHECK(brk[k] <= TXT_BREAK_MUST);
        if (c < n && off[c] == k) {
            enum txt_lb a = txt_p_lb(P[c - 1]), b = txt_p_lb(P[c]);
            int hard = a == TXT_LB_BK || a == TXT_LB_LF || a == TXT_LB_NL ||
                       (a == TXT_LB_CR && b != TXT_LB_LF);
            CHECK_EQ(brk[k] == TXT_BREAK_MUST, hard);
            c++;
        } else {
            CHECK_EQ(brk[k], TXT_BREAK_NONE);
        }
    }
    for (size_t k = 1; k < len; k++) {
        if (brk[k] != TXT_BREAK_MUST) continue;
        txt_linebreaks(text + k, len - k, sub);
        CHECK(memcmp(sub + 1, brk + k + 1, len - k) == 0);
        txt_linebreaks(text, k, sub);
        CHECK(memcmp(sub, brk, k + 1) == 0);
    }
    free(text); free(brk); free(sub);
}

/* Long runs that would be slow if anything were read over and over. */
static void long_runs(void) {
    static const uint32_t kinds[][3] = {
        { 0x301, 0x301, 0x301 }, { 0x200D, 0x200D, 0x200D }, { ' ', ' ', ' ' },
        { 0x1F1E8, 0x1F1E8, 0x1F1E8 }, { 0x94D, 0x93C, 0x93C }, { '1', ',', ',' },
        { '(', ' ', '"' }, { 0x1F468, 0x301, 0x301 }, { '$', '(', '.' }, { '"', 0x301, '"' },
    };
    size_t size = 1u << 20;
    for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        char *text = malloc(size);
        uint8_t *brk = malloc(size + 1);
        size_t len = 0, i = 0;
        while (len + 4 <= size) len += t_put(text + len, kinds[k][i++ ? 1 + i % 2 : 0]);
        txt_linebreaks(text, len, brk);
        CHECK_EQ(brk[len], TXT_BREAK_MUST);
        size_t at = 0;
        while (at < len) {
            size_t next = txt_next_grapheme(text, len, at);
            if (next <= at) break;
            at = next;
        }
        CHECK_EQ(at, len);
        free(text); free(brk);
    }
}

/* ---- bidi ------------------------------------------------------------- */

#define GUARD 32

/* n bytes of garbage with a guard behind them. */
static void *guarded(size_t n) {
    unsigned char *p = malloc(n + GUARD);
    memset(p, 0x5A + (int)rnd(100), n);
    memset(p + n, 0xC3, GUARD);
    return p;
}
static void unguard(void *p, size_t n) {
    unsigned char *c = p;
    for (size_t i = 0; i < GUARD; i++) CHECK_EQ(c[n + i], 0xC3);
    free(p);
}

static int is_removed(enum txt_bidi c) {
    return c == TXT_BIDI_BN || c == TXT_BIDI_LRE || c == TXT_BIDI_RLE ||
           c == TXT_BIDI_LRO || c == TXT_BIDI_RLO || c == TXT_BIDI_PDF;
}

struct chars { size_t n, off[1025]; enum txt_bidi cls[1024]; uint32_t cp[1024]; };

static void split(struct chars *c, const char *text, size_t len) {
    c->n = 0;
    for (size_t at = 0; at < len;) {
        c->off[c->n] = at;
        at = txt_utf8_next(text, len, at, &c->cp[c->n]);
        c->cls[c->n] = txt_p_bidi(txt_ucd_props(c->cp[c->n]));
        c->n++;
    }
    c->off[c->n] = len;
}

/* One line of characters [a, b): the runs must cover it once, and say what
 * L1 and L2 say when done character by character. */
static void check_line(const char *text, size_t len, int base, const uint8_t *levels,
                       const struct chars *c, size_t a, size_t b, int ltr) {
    size_t from = c->off[a], to = c->off[b];
    uint8_t lv[1024];
    int order[1024];
    for (size_t i = a; i < b; i++) { lv[i] = levels[c->off[i]]; order[i] = (int)i; }
    /* L1, backwards: from each separator and from the end of the line */
    int reset = 1;
    for (size_t i = b; i-- > a;) {
        enum txt_bidi k = c->cls[i];
        if (k == TXT_BIDI_S || k == TXT_BIDI_B) reset = 1;
        else if (!(k == TXT_BIDI_WS || k == TXT_BIDI_LRI || k == TXT_BIDI_RLI ||
                   k == TXT_BIDI_FSI || k == TXT_BIDI_PDI || is_removed(k)))
            reset = 0;
        if (reset) lv[i] = (uint8_t)base;
    }
    /* L2 on characters */
    for (int level = 126; level >= 1; level--) {
        int any_odd = 0;
        for (size_t i = a; i < b; i++) any_odd |= (lv[i] & 1) && lv[i] <= level;
        if (!any_odd) break;
        for (size_t i = a; i < b; i++) {
            if (lv[order[i]] < level) continue;
            size_t j = i;
            while (j < b && lv[order[j]] >= level) j++;
            for (size_t x = i, y = j - 1; x < y; x++, y--) { int t = order[x]; order[x] = order[y]; order[y] = t; }
            i = j - 1;
        }
    }
    size_t n = txt_bidi_line(text, len, base, levels, from, to, NULL, 0);
    CHECK(n <= to - from && (n || from == to));
    struct txt_bidi_run *runs = guarded(n * sizeof *runs);
    CHECK_EQ(txt_bidi_line(text, len, base, levels, from, to, runs, n), n);
    size_t v = a, covered = 0;
    for (size_t r = 0; r < n && !check_failures; r++) {
        CHECK(runs[r].start >= from && runs[r].start < runs[r].end && runs[r].end <= to);
        if (ltr) CHECK(!(runs[r].level & 1));
        size_t first = a, past;
        while (first < b && c->off[first] < runs[r].start) first++;
        for (past = first; past < b && c->off[past] < runs[r].end; past++) {}
        CHECK_EQ(c->off[first], runs[r].start);
        CHECK_EQ(c->off[past], runs[r].end);
        covered += past - first;
        for (size_t k = first; k < past; k++, v++) {
            int i = (int)(runs[r].level & 1 ? past - 1 - (k - first) : k);
            CHECK(v < b && order[v] == i);
            CHECK_EQ(runs[r].level, lv[k]);
        }
    }
    CHECK_EQ(covered, b - a); /* and each once: order[] is a permutation */
    if (n > 1) {
        runs[0].level = 200; /* too little room: nothing is written */
        CHECK_EQ(txt_bidi_line(text, len, base, levels, from, to, runs, n - 1), n);
        CHECK_EQ(runs[0].level, 200);
    }
    unguard(runs, n * sizeof *runs);
}

/* Other characters of the same class, of other UTF-8 lengths, none of them
 * a bracket. */
static uint32_t alike(uint32_t cp, enum txt_bidi c) {
    static const uint32_t same[TXT_BIDI_COUNT][3] = {
        [TXT_BIDI_L] = { 'x', 0x4E00, 0x20000 }, [TXT_BIDI_R] = { 0x05D0, 0x10800, 0x07C0 },
        [TXT_BIDI_AL] = { 0x0627, 0x1EE00, 0xFB50 }, [TXT_BIDI_EN] = { '7', 0x06F1, 0x1D7CE },
        [TXT_BIDI_WS] = { ' ', 0x2000, 0x3000 }, [TXT_BIDI_ON] = { '!', 0x2605, 0x1F600 },
        [TXT_BIDI_NSM] = { 0x0300, 0x0951, 0xE0100 },
    };
    enum txt_bracket_type kind;
    txt_bracket(cp, &kind);
    if (kind != TXT_BRACKET_NONE || !same[c][0]) return cp;
    uint32_t other = same[c][rnd(3)];
    CHECK_EQ(txt_p_bidi(txt_ucd_props(other)), c);
    return other;
}

static void check_bidi(const char *src, size_t len) {
    static struct chars c;
    char *text = malloc(len ? len : 1);
    if (len) memcpy(text, src, len);
    split(&c, text, len);

    /* paragraphs: they cover the text, and only their last character (or
     * CR LF) separates */
    for (size_t at = 0, i = 0; at < len;) {
        size_t end = txt_bidi_paragraph(text, len, at);
        CHECK(end > at && end <= len);
        if (end <= at) break;
        for (; i < c.n && c.off[i] < end; i++)
            if (c.cls[i] == TXT_BIDI_B && c.off[i + 1] != end)
                CHECK(c.cp[i] == '\r' && c.cp[i + 1] == '\n' && c.off[i + 2] == end);
        CHECK(end == len || c.cls[i - 1] == TXT_BIDI_B);
        at = end;
    }

    for (int d = 0; d < 3 && !check_failures; d++) {
        uint8_t *levels = guarded(len), *again = guarded(len);
        size_t work_size = TXT_BIDI_WORK_WORDS(len) * sizeof(uint32_t);
        uint32_t *work = guarded(work_size);
        int base = txt_bidi_levels(text, len, (enum txt_dir)d, levels, work);
        unguard(work, work_size);
        CHECK(base == 0 || base == 1);
        if (d != TXT_DIR_AUTO) CHECK_EQ(base, d == TXT_DIR_RTL);
        for (size_t i = 0; i < c.n; i++) {
            uint8_t l = levels[c.off[i]];
            CHECK(l >= base && l <= 126);
            for (size_t k = c.off[i] + 1; k < c.off[i + 1]; k++) CHECK_EQ(levels[k], l);
        }
        /* a given direction is the same as the one AUTO would find, and
         * what the arrays held before does not matter */
        work = guarded(work_size);
        CHECK_EQ(txt_bidi_levels(text, len, base ? TXT_DIR_RTL : TXT_DIR_LTR, again, work), base);
        CHECK(memcmp(levels, again, len) == 0);
        unguard(work, work_size);

        /* other characters of the same classes give the same levels */
        if (c.n <= 256) {
            char other[1024];
            size_t off[257], m = 0;
            for (size_t i = 0; i < c.n; i++) { off[i] = m; m += t_put(other + m, alike(c.cp[i], c.cls[i])); }
            uint8_t *lv2 = guarded(m);
            size_t size2 = TXT_BIDI_WORK_WORDS(m) * sizeof(uint32_t);
            uint32_t *work2 = guarded(size2);
            CHECK_EQ(txt_bidi_levels(other, m, (enum txt_dir)d, lv2, work2), base);
            for (size_t i = 0; i < c.n; i++) CHECK_EQ(lv2[off[i]], levels[c.off[i]]);
            unguard(work2, size2);
            unguard(lv2, m);
        }

        int ltr = txt_bidi_is_ltr(text, len, (enum txt_dir)d);
        if (ltr) {
            CHECK_EQ(base, 0);
            for (size_t i = 0; i < len; i++) CHECK(!(levels[i] & 1));
        }
        check_line(text, len, base, levels, &c, 0, c.n, ltr);
        for (int k = 0; k < 3 && c.n; k++) {
            size_t a = rnd((uint32_t)c.n + 1), b = rnd((uint32_t)c.n + 1);
            if (a > b) { size_t t = a; a = b; b = t; }
            check_line(text, len, base, levels, &c, a, b, ltr);
        }
        unguard(levels, len);
        unguard(again, len);
    }
    free(text);
}

/* Random text made of the characters that matter to bidi. */
static size_t bidi_text(char *text, size_t want) {
    static const uint32_t some[] = {
        'a', 'b', 0x05D0, 0x05D1, 0x0627, '1', '2', 0x0661, '+', '$', ',', 0x0300, 0x00AD,
        ' ', ' ', '\t', '!', '(', ')', '[', ']', '(', ')', 0x2329, 0x3009, 0x202A, 0x202B, 0x202C,
        0x202D, 0x202E, 0x2066, 0x2067, 0x2068, 0x2069, 0x2069, 0x2029, '\r', '\n',
    };
    size_t len = 0;
    uint32_t kinds = 2 + rnd(sizeof some / sizeof *some - 2), from = rnd(sizeof some / sizeof *some);
    for (size_t i = 0; i < want; i++) {
        uint32_t k = rnd(2) ? rnd(sizeof some / sizeof *some)
                            : (from + rnd(kinds)) % (sizeof some / sizeof *some);
        /* separators are rare */
        if ((some[k] == 0x2029 || some[k] == '\r' || some[k] == '\n') && rnd(8)) k = 0;
        len += t_put(text + len, some[k]);
    }
    return len;
}

/* 1 MiB of each hostile shape: a step that searched or read again would
 * take hours and meet the alarm. */
static void hostile(void) {
    /* head repeated to half of the size, then tail repeated */
    static const struct { const char *head, *tail; } shapes[] = {
        { "\xE2\x80\xAB", "a" },                         /* RLE */
        { "\xE2\x80\xAB\xE2\x80\xAA", "\xE2\x80\xAC" },  /* RLE LRE, PDF */
        { "\xE2\x81\xA7", "\xE2\x81\xA9" },              /* RLI, PDI */
        { "\xE2\x81\xA8", "\xE2\x81\xA9" },              /* FSI, PDI */
        { "\xE2\x81\xA8", "a" },                         /* FSI never closed */
        { "\xE2\x81\xA6" "a\xE2\x81\xA9", "\xE2\x81\xA6" "a\xE2\x81\xA9" }, /* one long chain */
        { "(", ")" },
        { "(", "]" },                                    /* closers that match nothing */
        { "()", "()" },
        { "(\xCC\x80", ")\xCC\x80" },
        { "(a)\xCC\x80\xCC\x80", "\xCC\x80" },           /* marks after a changed bracket */
        { "a(\xD7\x90)", "1" },
        { "$", "$" },
        { "1$", "+," },
        { "!", " " },
        { "a\xD7\x90", "1\xD8\xA7" },                    /* classes that alternate */
        { "\xC2\xAD", "\xE2\x80\xAC" },                  /* only removed ones */
        { "a\xC2\xAD\xC2\xAD\xC2\xAD", "\xC2\xAD" },     /* a sequence, then removed ones */
        { "\xE2\x81\xA7", "\xC2\xAD" },
        { "\xE2\x80\xAB\xD7\x90\xE2\x80\xAC" "a", " " }, /* many short sequences */
        { " ", "\t" },
    };
    size_t size = 1u << 20;
    char *text = malloc(size);
    for (size_t k = 0; k < sizeof shapes / sizeof *shapes; k++) {
        size_t len = 0, a = strlen(shapes[k].head), z = strlen(shapes[k].tail);
        while (len + a <= size / 2) { memcpy(text + len, shapes[k].head, a); len += a; }
        while (len + z <= size) { memcpy(text + len, shapes[k].tail, z); len += z; }
        uint8_t *levels = guarded(len);
        size_t work_size = TXT_BIDI_WORK_WORDS(len) * sizeof(uint32_t);
        uint32_t *work = guarded(work_size);
        for (int d = TXT_DIR_LTR; d <= TXT_DIR_RTL; d++) {
            int base = txt_bidi_levels(text, len, (enum txt_dir)d, levels, work);
            size_t n = txt_bidi_line(text, len, base, levels, 0, len, NULL, 0);
            struct txt_bidi_run *runs = guarded(n * sizeof *runs);
            CHECK_EQ(txt_bidi_line(text, len, base, levels, 0, len, runs, n), n);
            size_t covered = 0;
            for (size_t r = 0; r < n; r++) covered += runs[r].end - runs[r].start;
            CHECK_EQ(covered, len);
            unguard(runs, n * sizeof *runs);
        }
        unguard(work, work_size);
        unguard(levels, len);
    }
    /* runs at the two highest levels, so L2 has the most passes to make */
    size_t len = 0;
    for (int i = 0; i < 62; i++) len += t_put(text + len, 0x202B);
    while (len + 3 <= size) { len += t_put(text + len, 0x05D0); len += t_put(text + len, '1'); }
    uint8_t *levels = malloc(len);
    uint32_t *work = malloc(TXT_BIDI_WORK_WORDS(len) * sizeof *work);
    int base = txt_bidi_levels(text, len, TXT_DIR_LTR, levels, work);
    size_t n = txt_bidi_line(text, len, base, levels, 0, len, NULL, 0);
    struct txt_bidi_run *runs = malloc(n * sizeof *runs);
    CHECK(n > size / 8);
    CHECK_EQ(txt_bidi_line(text, len, base, levels, 0, len, runs, n), n);
    free(runs); free(levels); free(work); free(text);
}

int main(void) {
    alarm(300); /* a hang is a failure */
    fill_pool();
    char text[1024];
    for (int round = 0; round < 40000 && !check_failures; round++) {
        size_t len = 0, want = rnd(48);
        int mode = round % 4;
        if (mode == 0) {          /* any bytes */
            for (size_t i = 0; i < want * 2; i++) text[len++] = (char)rnd(256);
        } else {
            for (size_t i = 0; i < want; i++) {
                if (mode == 1) {  /* any code point */
                    uint32_t c = rnd(0x110000);
                    if (c >= 0xD800 && c <= 0xDFFF) c = 0xFFFD;
                    len += t_put(text + len, c);
                } else {          /* every kind, often repeated */
                    uint32_t c = pool[rnd(npool)];
                    if (mode == 3 && rnd(2)) c = pool[rnd(24)];
                    len += t_put(text + len, c);
                    if (rnd(6) == 0 && i + 1 < want) { len += t_put(text + len, c); i++; }
                }
            }
            if (rnd(8) == 0 && len) len -= 1 + rnd(len < 3 ? (uint32_t)len : 3); /* cut off */
        }
        check_text(text, len);
        check_bidi(text, len);
    }
    for (int round = 0; round < 60000 && !check_failures; round++)
        check_bidi(text, bidi_text(text, rnd(round % 16 ? 24 : 200)));
    long_runs();
    hostile();
    CHECK_DONE("fuzz_ucd");
}
