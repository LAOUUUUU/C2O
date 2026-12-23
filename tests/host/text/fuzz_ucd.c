/* Random bytes and random code points through the decoder, the cluster
 * walker and the line breaker, with fixed seeds.
 *
 * The walker keeps state and starts afresh at every boundary, so it is
 * compared with a slow reading of GB1 to GB999 that always looks back to
 * the start of the text. Line breaks must not depend on anything across a
 * mandatory break. */
#include <string.h>
#include <unistd.h>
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
    }
    long_runs();
    CHECK_DONE("fuzz_ucd");
}
