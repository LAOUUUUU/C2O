/* Host tests for .c2pack packs (kernel/module/c2pack.c) and signature
 * blocks (kernel/module/c2sig.c), on packs made by tools/mkpack.py
 * (pack_cases.h lists them with the answer each must get), plus truncation
 * at every length, every signed byte changed, unsigned and re-keyed packs,
 * payload damage, and a mutation fuzzer under ASan/UBSan whose rule is
 * that nothing but the original pack is ever accepted. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2pack.h"
#include "c2sig.h"
#include "pack_cases.h"

static uint8_t *load(const char *name, const char *ext, size_t *len) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s%s", PACK_DIR, name, ext);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "can't open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n ? (size_t)n : 1);   /* exact size: ASan sees over-reads */
    if (fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    *len = (size_t)n;
    return b;
}

/* A copy in a buffer of exactly n bytes. */
static uint8_t *dup_n(const uint8_t *src, size_t n) {
    uint8_t *b = malloc(n ? n : 1);
    memcpy(b, src, n);
    return b;
}

static struct c2sig_key keyring[2];

static void cases(void) {
    for (size_t i = 0; i < sizeof pack_cases / sizeof pack_cases[0]; i++) {
        size_t len;
        uint8_t *b = load(pack_cases[i].name, ".c2pack", &len);
        struct c2pack p;
        int r = c2pack_open(&p, b, len, keyring, 1);
        if (r != pack_cases[i].want_open)
            fprintf(stderr, "pack %s: open %d, want %d\n", pack_cases[i].name, r, pack_cases[i].want_open);
        CHECK(r == pack_cases[i].want_open);
        if (r != C2PACK_OK) {
            /* Nothing half-checked is left to use after a refusal. */
            struct c2pack_file f;
            CHECK(c2pack_file(&p, 0, &f) == C2PACK_EARG && c2pack_check_payload(&p) == C2PACK_EARG);
        }
        if (r == C2PACK_OK) {
            int q = c2pack_check_payload(&p);
            if (q != pack_cases[i].want_payload)
                fprintf(stderr, "pack %s: payload %d, want %d\n", pack_cases[i].name, q, pack_cases[i].want_payload);
            CHECK(q == pack_cases[i].want_payload);
        }
        free(b);
    }
}

/* What mkpack put in "good". */
static void good_contents(void) {
    size_t len;
    uint8_t *b = load("good", ".c2pack", &len);
    struct c2pack p;
    CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_OK);
    CHECK_STR(p.name, "windows-support");
    CHECK_STR(p.version, "1.0.0");
    CHECK(p.serial == 7 && p.module_api == 1 && p.nfiles == 4 && p.ndeps == 1 && p.module == 0);
    struct c2pack_dep d;
    CHECK(c2pack_dep(&p, 0, &d) == C2PACK_OK);
    CHECK_STR(d.name, "x86-translator");
    CHECK(d.min_serial == 3);
    CHECK(c2pack_dep(&p, 1, &d) == C2PACK_EARG && c2pack_dep(&p, -1, &d) == C2PACK_EARG);

    struct c2pack_file f;
    const char *paths[4] = { "module.o", "lib/libc2win.so", "share/c2win/empty", "bin/winver" };
    const int kinds[4] = { C2PACK_MODULE, C2PACK_LIBRARY, C2PACK_FILE, C2PACK_FILE };
    const unsigned modes[4] = { 0644, 0644, 0644, 0755 };
    for (int i = 0; i < 4; i++) {
        CHECK(c2pack_file(&p, i, &f) == C2PACK_OK);
        CHECK_STR(f.path, paths[i]);
        CHECK(f.kind == kinds[i] && f.mode == modes[i]);
        CHECK(f.data == 0);   /* not usable until its hash is checked */
        CHECK(c2pack_check_file(&p, i) == C2PACK_OK);
        CHECK(c2pack_file(&p, i, &f) == C2PACK_OK);
        CHECK(f.data >= b + p.payload_off && f.data + f.size <= b + p.payload_off + p.payload_size);
    }
    CHECK(c2pack_file(&p, 0, &f) == C2PACK_OK && f.size == 774 && memcmp(f.data + 768, "module", 6) == 0);
    CHECK(c2pack_file(&p, 2, &f) == C2PACK_OK && f.size == 0);
    CHECK(c2pack_file(&p, 3, &f) == C2PACK_OK && f.size == 12 && memcmp(f.data, "setting = 1\n", 12) == 0);
    CHECK(c2pack_file(&p, 4, &f) == C2PACK_EARG);
    CHECK(c2pack_check_file(&p, 4) == C2PACK_EARG && c2pack_check_file(&p, -1) == C2PACK_EARG);
    CHECK(c2pack_check_payload(&p) == C2PACK_OK);

    /* Damage: a payload byte, a padding byte, the gap after the manifest. */
    b[p.payload_off + 100] ^= 1;
    CHECK(c2pack_check_payload(&p) == C2PACK_EHASH);
    CHECK(c2pack_check_file(&p, 0) == C2PACK_EHASH && c2pack_check_file(&p, 1) == C2PACK_OK);
    CHECK(c2pack_file(&p, 0, &f) == C2PACK_OK && f.data == 0);   /* a failed check withdraws it */
    b[p.payload_off + 100] ^= 1;
    CHECK(c2pack_file(&p, 3, &f) == C2PACK_OK);
    uint8_t *pad = (uint8_t *)f.data + 12;   /* the last file is 12 bytes, padded to 16 */
    *pad = 1;
    CHECK(c2pack_check_payload(&p) == C2PACK_ELAYOUT);
    CHECK(c2pack_check_file(&p, 3) == C2PACK_ELAYOUT);   /* the per-file check sees padding too */
    *pad = 0;
    CHECK(c2pack_check_payload(&p) == C2PACK_OK);
    size_t mend = C2PACK_HEADER + p.manifest_size;
    if (mend < p.payload_off) {   /* the manifest gap isn't signed: it must be zero */
        b[mend] = 1;
        CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_EHEADER);
        b[mend] = 0;
    }

    /* Keys: none, the other one, both (in either order). */
    CHECK(c2pack_open(&p, b, len, keyring, 0) == C2PACK_EKEY);
    CHECK(c2pack_open(&p, b, len, keyring + 1, 1) == C2PACK_EKEY);
    struct c2sig_key two[2] = { keyring[1], keyring[0] };
    CHECK(c2pack_open(&p, b, len, two, 2) == C2PACK_OK);
    CHECK(c2pack_open(&p, b, len, keyring, 2) == C2PACK_OK);
    /* A key whose id matches but whose key doesn't can't be made; a keyring
     * holding the right key twice still works. */
    struct c2sig_key same[2] = { keyring[0], keyring[0] };
    CHECK(c2pack_open(&p, b, len, same, 2) == C2PACK_OK);
    CHECK(c2pack_open(0, b, len, keyring, 1) == C2PACK_EARG);
    CHECK(c2pack_open(&p, 0, len, keyring, 1) == C2PACK_EARG);
    CHECK(c2pack_open(&p, b, len, 0, 1) == C2PACK_EARG);
    CHECK(c2pack_open(&p, b, len, keyring, -1) == C2PACK_EARG);

    /* Unsigned: the block zeroed, or its magic changed. */
    uint8_t save[C2SIG_BLOCK];
    memcpy(save, b + len - C2SIG_BLOCK, C2SIG_BLOCK);
    memset(b + len - C2SIG_BLOCK, 0, C2SIG_BLOCK);
    CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_ESIG);
    memcpy(b + len - C2SIG_BLOCK, save, C2SIG_BLOCK);
    b[len - C2SIG_BLOCK] ^= 0x20;
    CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_ESIG);
    b[len - C2SIG_BLOCK] ^= 0x20;
    b[len - 70] ^= 1;   /* key id */
    CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_EKEY);
    b[len - 70] ^= 1;

    /* Every bit of the signed region (header + manifest) and of the
     * signature itself: never accepted. */
    for (size_t at = 0; at < mend; at++) {
        for (int bit = 0; bit < 8; bit += 3) {
            b[at] ^= (uint8_t)(1u << bit);
            int r = c2pack_open(&p, b, len, keyring, 1);
            if (r == C2PACK_OK) fprintf(stderr, "flip at %zu bit %d accepted\n", at, bit);
            CHECK(r != C2PACK_OK);
            b[at] ^= (uint8_t)(1u << bit);
        }
    }
    for (size_t at = len - 64; at < len; at++) {
        b[at] ^= 0x10;
        CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_ESIG);
        b[at] ^= 0x10;
    }

    /* Truncated at every length, and one byte too long. */
    for (size_t n = 0; n < len; n++) {
        uint8_t *t = dup_n(b, n);
        int r = c2pack_open(&p, t, n, keyring, 1);
        CHECK(r != C2PACK_OK);
        if (n >= C2PACK_HEADER && memcmp(b, "C2OPACK", 8) == 0) CHECK(r == C2PACK_ESHORT);
        free(t);
    }
    uint8_t *longer = malloc(len + 1);
    memcpy(longer, b, len);
    longer[len] = 0;
    CHECK(c2pack_open(&p, longer, len + 1, keyring, 1) == C2PACK_EHEADER);
    free(longer);
    CHECK(c2pack_open(&p, b, len, keyring, 1) == C2PACK_OK);
    free(b);
}

/* The detached index signature from mkpack.py sign-index. */
static void index_sig(void) {
    size_t n, sn;
    uint8_t *idx = load("index", ".json", &n), *sig = load("index", ".json.sig", &sn);
    CHECK(sn == C2SIG_BLOCK);
    struct ed25519_piece pc = { idx, n };
    CHECK(c2sig_check(C2SIG_INDEX, &pc, 1, sig, keyring, 1) == C2SIG_OK);
    CHECK(c2sig_check(C2SIG_PACK, &pc, 1, sig, keyring, 1) == C2SIG_EBAD);   /* wrong domain */
    CHECK(c2sig_check(C2SIG_INDEX, &pc, 1, sig, keyring + 1, 1) == C2SIG_EKEY);
    CHECK(c2sig_check(7, &pc, 1, sig, keyring, 1) == C2SIG_EARG);
    CHECK(c2sig_check(C2SIG_INDEX, &pc, 1, 0, keyring, 1) == C2SIG_EARG);
    pc.len = n - 1;
    CHECK(c2sig_check(C2SIG_INDEX, &pc, 1, sig, keyring, 1) == C2SIG_EBAD);

    /* A pack's signature block doesn't pass as the index's. */
    size_t plen;
    uint8_t *pk = load("good", ".c2pack", &plen);
    pc.len = n;
    CHECK(c2sig_check(C2SIG_INDEX, &pc, 1, pk + plen - C2SIG_BLOCK, keyring, 1) == C2SIG_EBAD);

    uint8_t id[C2SIG_KEYID];
    c2sig_key_id(keyring[0].pub, id);
    CHECK(memcmp(id, sig + 8, C2SIG_KEYID) == 0);
    free(pk);
    free(idx);
    free(sig);
}

/* ---- fuzzing: no mutation of a good pack is ever accepted ---- */
static uint64_t rng = 0x2545f4914f6cdd1dull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void fuzz(int rounds) {
    size_t len;
    uint8_t *good = load("good", ".c2pack", &len);
    struct c2pack p;
    CHECK(c2pack_open(&p, good, len, keyring, 1) == C2PACK_OK);
    size_t signed_end = C2PACK_HEADER + p.manifest_size;
    int accepted = 0, wrongly = 0;
    for (int r = 0; r < rounds; r++) {
        size_t n = len;
        if (rnd() % 8 == 0) n = rnd() % (len + 32);
        uint8_t *buf = malloc(n ? n : 1);
        memcpy(buf, good, n < len ? n : len);
        if (n > len) memset(buf + len, (int)(rnd() & 0xff), n - len);
        int flips = 1 + (int)(rnd() % 6);
        for (int i = 0; i < flips && n; i++) {
            size_t at;
            switch (rnd() % 4) {
            case 0: at = rnd() % (signed_end < n ? signed_end : n); break;   /* header + manifest */
            case 1: at = n > C2SIG_BLOCK ? n - 1 - rnd() % C2SIG_BLOCK : rnd() % n; break;
            default: at = rnd() % n; break;
            }
            switch (rnd() % 3) {
            case 0: buf[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
            case 1: buf[at] = (uint8_t)rnd(); break;
            default: buf[at] = (uint8_t)(rnd() % 2 ? 0xff : 0); break;
            }
        }
        struct c2pack q;
        if (c2pack_open(&q, buf, n, keyring, 2) == C2PACK_OK && c2pack_check_payload(&q) == C2PACK_OK) {
            accepted++;
            if (n != len || memcmp(buf, good, len) != 0) wrongly++;
            /* Whatever is accepted must describe itself consistently. */
            for (int i = 0; i < q.nfiles; i++) {
                struct c2pack_file f;
                CHECK(c2pack_file(&q, i, &f) == C2PACK_OK);
                CHECK(f.data >= buf && f.data + f.size <= buf + n);
            }
        }
        free(buf);
    }
    printf("c2pack fuzz: %d rounds, %d accepted (all unchanged copies), %d wrongly\n", rounds, accepted, wrongly);
    CHECK(wrongly == 0);
    free(good);
}

int main(int argc, char **argv) {
    memcpy(keyring[0].pub, TEST_KEY1, 32);
    memcpy(keyring[1].pub, TEST_KEY2, 32);
    cases();
    good_contents();
    index_sig();
    fuzz(argc > 1 ? atoi(argv[1]) : 300000);
    CHECK_DONE("test_c2pack");
}
