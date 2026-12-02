/* Host tests for C2O's name folding (kernel/lib/fold.c, decision 024):
 * WTF-8 validation, the frozen Unicode 17.0 per-UTF-16-unit uppercase
 * table, folding whole names. Known answers, every BMP unit, the table
 * against the Mac's ICU (when built on macOS), and 300,000 random byte
 * strings against an independent reference decoder. Run under ASan/UBSan.
 * Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "fold.h"

#ifdef __APPLE__
/* ICU's C API in macOS's libicucore (simple case mapping, character age). */
int32_t u_toupper(int32_t c);
void u_charAge(int32_t c, uint8_t version[4]);
void u_getUnicodeVersion(uint8_t version[4]);
#endif

static uint64_t rng = 0x243f6a8885a308d3ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* ---- an independent reference: decode to code points one way, fold with
 * a linear search of the table, encode back ---- */
static int ref_decode(const uint8_t *s, size_t n, uint32_t *cp, size_t *ncp) {
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        uint8_t b = s[i];
        uint32_t c;
        size_t len;
        if (b < 0x80) { c = b; len = 1; }
        else if ((b & 0xe0) == 0xc0) { c = b & 0x1f; len = 2; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0f; len = 3; }
        else if ((b & 0xf8) == 0xf0) { c = b & 0x07; len = 4; }
        else return -1;
        if (i + len > n) return -1;
        for (size_t j = 1; j < len; j++) {
            if ((s[i + j] & 0xc0) != 0x80) return -1;
            c = c << 6 | (s[i + j] & 0x3f);
        }
        static const uint32_t min[5] = { 0, 0, 0x80, 0x800, 0x10000 };
        if (c < min[len] || c > 0x10ffff) return -1;
        /* WTF-8: a high surrogate directly followed by a low one must have
         * been written as one 4-byte sequence. */
        if (k && c >= 0xdc00 && c <= 0xdfff && cp[k - 1] >= 0xd800 && cp[k - 1] <= 0xdbff) return -1;
        cp[k++] = c;
        i += len;
    }
    *ncp = k;
    return 0;
}

static size_t ref_encode(const uint32_t *cp, size_t n, uint8_t *o) {
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = cp[i];
        if (c < 0x80) o[k++] = (uint8_t)c;
        else if (c < 0x800) { o[k++] = (uint8_t)(0xc0 | c >> 6); o[k++] = (uint8_t)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) {
            o[k++] = (uint8_t)(0xe0 | c >> 12);
            o[k++] = (uint8_t)(0x80 | (c >> 6 & 0x3f));
            o[k++] = (uint8_t)(0x80 | (c & 0x3f));
        } else {
            o[k++] = (uint8_t)(0xf0 | c >> 18);
            o[k++] = (uint8_t)(0x80 | (c >> 12 & 0x3f));
            o[k++] = (uint8_t)(0x80 | (c >> 6 & 0x3f));
            o[k++] = (uint8_t)(0x80 | (c & 0x3f));
        }
    }
    return k;
}

static uint32_t ref_unit(uint32_t c) {
    if (c >= 0x10000) return c;
    for (size_t i = 0; i < fold_table_size(); i++) {
        uint32_t from, to;
        fold_table_entry(i, &from, &to);
        if (from == c) return to;
    }
    return c;
}

/* fold of a C string; "!" + error on failure. */
static const char *F(const char *s) {
    static char out[3 * C2O_NAME_MAX + 8];
    int r = fold_name(s, strlen(s), out, sizeof out);
    if (r < 0) { snprintf(out, sizeof out, "!%d", r); return out; }
    out[r] = 0;
    return out;
}

static int valid(const char *s, size_t n) { return wtf8_check(s, n) == 0; }

int main(void) {
    /* ---- the table itself ---- */
    CHECK(FOLD_UNICODE_MAJOR == 17 && FOLD_UNICODE_MINOR == 0);
    CHECK(fold_table_size() == 1198);
    uint32_t prev = 0;
    for (size_t i = 0; i < fold_table_size(); i++) {
        uint32_t from, to;
        fold_table_entry(i, &from, &to);
        CHECK(i == 0 || from > prev);                         /* sorted, no duplicates */
        CHECK(from != to && from < 0x10000 && to < 0x10000);
        CHECK(!(from >= 0xd800 && from <= 0xdfff));          /* surrogates map to themselves */
        prev = from;
    }

    /* ---- known answers (per unit) ---- */
    CHECK(fold_unit('a') == 'A' && fold_unit('z') == 'Z' && fold_unit('A') == 'A' && fold_unit('0') == '0');
    CHECK(fold_unit(0x00e9) == 0x00c9);   /* é -> É */
    CHECK(fold_unit(0x00df) == 0x00df);   /* ß: its uppercase is two letters, so no simple mapping */
    CHECK(fold_unit(0x1e9e) == 0x1e9e);   /* capital sharp s is already uppercase */
    CHECK(fold_unit(0x0131) == 'I');      /* dotless i folds to I, so "ı" equals "i" */
    CHECK(fold_unit(0x017f) == 'S');      /* long s folds to S */
    CHECK(fold_unit(0x212a) == 0x212a);   /* the Kelvin sign is uppercase: not the letter K */
    CHECK(fold_unit(0x01c5) == 0x01c4);   /* the titlecase digraph Dž -> DŽ */
    CHECK(fold_unit(0x0250) == 0x2c6f);   /* a 2-byte letter whose uppercase takes 3 bytes */
    CHECK(fold_unit(0x1f80) == 0x1f88);   /* simple mapping, not the full "ἈΙ" */
    CHECK(fold_unit(0x03c3) == 0x03a3 && fold_unit(0x03c2) == 0x03a3);   /* both sigmas */
    CHECK(fold_unit(0xd800) == 0xd800 && fold_unit(0xdfff) == 0xdfff);
    CHECK(fold_unit(0x10428) == 0x10428);  /* Deseret small letter: above the BMP, never folded */
    CHECK(fold_unit(0xff41) == 0xff21);   /* fullwidth a -> fullwidth A */

    /* ---- every BMP unit: folding twice changes nothing ---- */
    int idem = 1;
    for (uint32_t c = 0; c < 0x10000; c++)
        if (fold_unit(fold_unit(c)) != fold_unit(c)) { idem = 0; fprintf(stderr, "  not idempotent at %04x\n", c); }
    CHECK(idem);

#ifdef __APPLE__
    /* ---- the table against ICU: equal, except for characters (or
     * uppercase partners) ICU knows from a later Unicode version ---- */
    uint8_t uv[4];
    u_getUnicodeVersion(uv);
    int newer = 0, agree = 1;
    for (uint32_t c = 0; c < 0x10000; c++) {
        int32_t u = u_toupper((int32_t)c);
        uint32_t want = (u >= 0 && u < 0x10000) ? (uint32_t)u : c;
        if (want == fold_unit(c)) continue;
        uint8_t a1[4], a2[4];
        u_charAge((int32_t)c, a1);
        u_charAge((int32_t)want, a2);
        int later = a1[0] > 17 || a2[0] > 17;
        if (later) { newer++; continue; }
        agree = 0;
        fprintf(stderr, "  %04x: ICU %04x, ours %04x\n", c, want, fold_unit(c));
    }
    CHECK(agree);
    printf("fold: ICU has Unicode %d.%d; %d differences from characters newer than 17.0\n", uv[0], uv[1], newer);
#endif

    /* ---- WTF-8 ---- */
    CHECK(valid("", 0) && valid("abc", 3));
    CHECK(valid("\xc3\xa9", 2));                      /* é */
    CHECK(valid("\xe2\x82\xac", 3));                  /* € */
    CHECK(valid("\xf0\x9f\x98\x80", 4));              /* U+1F600 */
    CHECK(valid("\xf4\x8f\xbf\xbf", 4));              /* U+10FFFF */
    CHECK(valid("\xed\xa0\x80", 3));                  /* a lone high surrogate */
    CHECK(valid("\xed\xbf\xbf", 3));                  /* a lone low surrogate */
    CHECK(valid("\xed\xbf\xbf\xed\xa0\x80", 6));      /* low then high: two lone ones */
    CHECK(!valid("\xed\xa0\x80\xed\xb0\x80", 6));     /* high then low: must be the 4-byte form */
    CHECK(!valid("\xc0\x80", 2) && !valid("\xc1\xbf", 2));            /* overlong */
    CHECK(!valid("\xe0\x80\x80", 3) && !valid("\xe0\x9f\xbf", 3));    /* overlong */
    CHECK(!valid("\xf0\x80\x80\x80", 4) && !valid("\xf0\x8f\xbf\xbf", 4));
    CHECK(!valid("\xf4\x90\x80\x80", 4));             /* above U+10FFFF */
    CHECK(!valid("\xf5\x80\x80\x80", 4) && !valid("\xff", 1) && !valid("\xfe", 1));
    CHECK(!valid("\x80", 1) && !valid("a\xbf", 2));   /* stray continuation */
    CHECK(!valid("\xc3", 1) && !valid("\xe2\x82", 2) && !valid("\xf0\x9f\x98", 3));   /* cut short */
    CHECK(!valid("\xc3\x28", 2));                     /* not a continuation */

    /* ---- whole names ---- */
    CHECK_STR(F("Hello.TXT"), "HELLO.TXT");
    CHECK_STR(F("hello.txt"), "HELLO.TXT");
    CHECK_STR(F("\xc3\xa9t\xc3\xa9"), "\xc3\x89T\xc3\x89");           /* été -> ÉTÉ */
    CHECK_STR(F("stra\xc3\x9f" "e"), "STRA\xc3\x9f" "E");             /* ß stays */
    CHECK_STR(F("\xc4\xb1"), "I");                                    /* ı -> I: the name shrinks */
    CHECK_STR(F("\xc9\x90"), "\xe2\xb1\xaf");                         /* ɐ -> Ɐ: it grows */
    CHECK_STR(F("\xed\xa0\x80x"), "\xed\xa0\x80X");                   /* lone surrogate kept */
    CHECK_STR(F("\xf0\x90\x90\xa8"), "\xf0\x90\x90\xa8");             /* above the BMP kept */
    CHECK_STR(F("a\xff"), "!-30");                                    /* C2O_EILSEQ */
    CHECK(C2O_EILSEQ == -30);
    /* The output buffer: too small is refused, never overrun. */
    char small[4];
    CHECK(fold_name("abcd", 4, small, 4) == 4);
    CHECK(fold_name("abcde", 5, small, 4) == C2O_ENAMETOOLONG);
    CHECK(fold_name("\xc9\x90", 2, small, 2) == C2O_ENAMETOOLONG);
    /* The worst growth is 3/2: 127 x "ɐ" (254 bytes) folds to 381 bytes. */
    char big[C2O_NAME_MAX], bout[FOLD_OUT_MAX(C2O_NAME_MAX)];
    for (int i = 0; i < 127; i++) { big[2 * i] = (char)0xc9; big[2 * i + 1] = (char)0x90; }
    CHECK(fold_name(big, 254, bout, sizeof bout) == 381);
    CHECK(FOLD_OUT_MAX(C2O_NAME_MAX) >= 382);
    /* fold_equal: the comparison a folding file system uses. */
    CHECK(fold_equal("Readme.md", 9, "README.MD", 9) == 1);
    CHECK(fold_equal("readme", 6, "readmf", 6) == 0);
    CHECK(fold_equal("ab", 2, "A", 1) == 0 && fold_equal("a", 1, "AB", 2) == 0);   /* a prefix isn't equal */
    CHECK(fold_equal("", 0, "", 0) == 1 && fold_equal("", 0, "x", 1) == 0);
    CHECK(fold_equal("\xc4\xb1", 2, "i", 1) == 1);
    CHECK(fold_equal("K", 1, "\xe2\x84\xaa", 3) == 0);
    CHECK(fold_equal("\xff", 1, "\xff", 1) == C2O_EILSEQ);

    /* ---- fuzz: random byte strings, biased towards UTF-8 shapes ---- */
    int good = 0, bad = 0;
    for (int it = 0; it < 300000; it++) {
        uint8_t in[64];
        size_t n = 0, want = next() % 40;
        while (n < want) {
            unsigned kind = (unsigned)(next() % 10);
            uint32_t c;
            if (kind < 3) c = (uint32_t)(next() % 0x80);
            else if (kind < 5) c = 0x80 + (uint32_t)(next() % 0x780);
            else if (kind < 7) c = 0x800 + (uint32_t)(next() % 0xf800);
            else if (kind < 8) c = 0xd800 + (uint32_t)(next() % 0x800);
            else if (kind < 9) c = 0x10000 + (uint32_t)(next() % 0x100000);
            else { in[n++] = (uint8_t)next(); continue; }      /* a raw byte */
            uint8_t tmp[4];
            size_t l = ref_encode(&c, 1, tmp);
            if (n + l > sizeof in) break;
            memcpy(in + n, tmp, l);
            n += l;
        }
        uint32_t cp[64];
        size_t ncp;
        int rv = ref_decode(in, n, cp, &ncp);
        int ok = wtf8_check((const char *)in, n) == 0;
        if (ok != (rv == 0)) {
            CHECK(ok == (rv == 0));
            fprintf(stderr, "  validity differs (%zu bytes)\n", n);
            if (check_failures > 10) break;
            continue;
        }
        char out[FOLD_OUT_MAX(64)];
        int r = fold_name((const char *)in, n, out, sizeof out);
        if (!ok) { CHECK(r == C2O_EILSEQ); bad++; continue; }
        good++;
        for (size_t i = 0; i < ncp; i++) cp[i] = ref_unit(cp[i]);
        uint8_t ref[3 * 64];
        size_t rl = ref_encode(cp, ncp, ref);
        CHECK(r >= 0 && (size_t)r == rl && !memcmp(out, ref, rl));
        CHECK((size_t)r <= n + n / 2);
        CHECK(wtf8_check(out, (size_t)r) == 0);                  /* folding keeps it WTF-8 */
        char again[FOLD_OUT_MAX(96)];
        int r2 = fold_name(out, (size_t)r, again, sizeof again);  /* and is idempotent */
        CHECK(r2 == r && !memcmp(again, out, (size_t)r));
        CHECK(fold_equal((const char *)in, n, out, (size_t)r) == 1);
    }
    printf("fold fuzz: 300000 strings, %d valid, %d refused\n", good, bad);
    CHECK(good > 50000 && bad > 50000);
    CHECK_DONE("fold");
}
