/* PHC strings and unpadded base64. The example is the PHC text's own. */
#include "auth_test.h"

static const char example[] = "$argon2id$v=19$m=65536,t=2,p=1$gZiV/M1gPc22ElAH/Jh1Hw$CWOrkoo7oJBQ/iyh7uJ0LO2aLEfrHwTWllSAxT0zRno";

static int parse(const char *s, size_t n, struct auth_phc *h) {
    char *e = exact(s, n);
    memset(h, 0xAA, sizeof *h);
    int r = auth_phc_parse(e, n, h);
    if (r) CHECK(all_zero(h, sizeof *h));
    drop(e, n);
    return r;
}
static int parse_str(const char *s) { struct auth_phc h; return parse(s, strlen(s), &h); }

static void the_example(void) {
    static const uint8_t salt[] = "\x81\x98\x95\xFC\xCD`=\xCD\xB6\x12P\a\xFC\x98u\x1F";
    struct auth_phc h;
    char buf[AUTH_PHC_MAX + 1];
    size_t n = sizeof example - 1, len = 0;
    CHECK(parse(example, n, &h) == AUTH_OK);
    CHECK(h.cost.m == 65536 && h.cost.t == 2 && h.cost.p == 1);
    CHECK(h.saltlen == 16 && memcmp(h.salt, salt, 16) == 0 && h.hashlen == 32);
    CHECK(auth_phc_format(&h, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(len == n && memcmp(buf, example, n) == 0);
    /* and the hash is that of the text's password and secret */
    struct auth_argon2 in = { "hunter2", h.salt, "pepper", NULL, 7, 16, 6, 0, h.cost };
    struct auth_block *mem = malloc(65536 * sizeof *mem);
    uint8_t tag[32];
    CHECK(auth_argon2id(&in, mem, 65536, tag, 32) == AUTH_OK);
    CHECK(memcmp(tag, h.hash, 32) == 0);
    free(mem);
    /* every shorter buffer is refused and not overrun */
    for (size_t cap = 0; cap < n; cap++) {
        char *small = exact(example, cap);
        CHECK(auth_phc_format(&h, small, cap, &len) == AUTH_ESPACE);
        drop(small, cap);
    }
    char *full = exact(example, n);
    CHECK(auth_phc_format(&h, full, n, &len) == AUTH_OK && len == n);
    drop(full, n);
    /* every truncation; those that still end in a long enough hash are
     * other, valid strings */
    for (size_t i = 0; i < n; i++) {
        int r = parse(example, i, &h);
        if (r == AUTH_OK) {
            CHECK(h.hashlen >= AUTH_HASH_MIN && h.hashlen < 32);
            CHECK(auth_phc_format(&h, buf, sizeof buf, &len) == AUTH_OK && len == i && !memcmp(buf, example, i));
        } else CHECK(r == AUTH_EFORMAT);
    }
}

#define SALT "$gZiV/M1gPc22ElAH/Jh1Hw"
#define HASH "$CWOrkoo7oJBQ/iyh7uJ0LO2aLEfrHwTWllSAxT0zRno"
static void refused(void) {
    static const char *const bad[] = {
        "", "$", "argon2id$v=19$m=8,t=1,p=1" SALT HASH, "$argon2i$v=19$m=8,t=1,p=1" SALT HASH,
        "$argon2d$v=19$m=8,t=1,p=1" SALT HASH, "$Argon2id$v=19$m=8,t=1,p=1" SALT HASH,
        "$argon2id$v=16$m=8,t=1,p=1" SALT HASH, "$argon2id$v=019$m=8,t=1,p=1" SALT HASH,
        "$argon2id$m=8,t=1,p=1" SALT HASH, "$argon2id$v=19$t=1,m=8,p=1" SALT HASH,
        "$argon2id$v=19$m=8,t=1" SALT HASH, "$argon2id$v=19$m=8,p=1,t=1" SALT HASH,
        "$argon2id$v=19$m=08,t=1,p=1" SALT HASH, "$argon2id$v=19$m=+8,t=1,p=1" SALT HASH,
        "$argon2id$v=19$m= 8,t=1,p=1" SALT HASH, "$argon2id$v=19$m=-8,t=1,p=1" SALT HASH,
        "$argon2id$v=19$m=,t=1,p=1" SALT HASH, "$argon2id$v=19$m=8,t=,p=1" SALT HASH,
        "$argon2id$v=19$m=8,t=1,p=" SALT HASH, "$argon2id$v=19$m=8,t=01,p=1" SALT HASH,
        "$argon2id$v=19$m=8,t=1,p=01" SALT HASH, "$argon2id$v=19$m=0x8,t=1,p=1" SALT HASH,
        "$argon2id$v=19$m=8,t=1,p=1,keyid=AA" SALT HASH, "$argon2id$v=19$m=8,t=1,p=1,data=AA" SALT HASH,
        "$argon2id$v=19$m=8,t=1,p=1," SALT HASH, "$argon2id$v=19$m=8,t=1,p=1" SALT,
        "$argon2id$v=19$m=8,t=1,p=1" SALT "$", "$argon2id$v=19$m=8,t=1,p=1$" HASH,
        "$argon2id$v=19$m=8,t=1,p=1" SALT HASH "$", "$argon2id$v=19$m=8,t=1,p=1" SALT HASH "=",
        "$argon2id$v=19$m=8,t=1,p=1" SALT HASH "\n", "$argon2id$v=19$m=8,t=1,p=1" SALT HASH " ",
        " $argon2id$v=19$m=8,t=1,p=1" SALT HASH, "$argon2id$v=19$m=8,t=1,p=1$gZiV/M1gPc22ElAH/Jh1Hw==" HASH,
        /* bits that no byte uses: x instead of w, p instead of o */
        "$argon2id$v=19$m=8,t=1,p=1$gZiV/M1gPc22ElAH/Jh1Hx" HASH,
        "$argon2id$v=19$m=8,t=1,p=1" SALT "$CWOrkoo7oJBQ/iyh7uJ0LO2aLEfrHwTWllSAxT0zRnp",
        "$argon2id$v=19$m=8,t=1,p=1$gZiV-M1gPc22ElAH_Jh1Hw" HASH,
        /* numbers past 32 and 64 bits */
        "$argon2id$v=19$m=4294967296,t=1,p=1" SALT HASH, "$argon2id$v=19$m=4294967304,t=1,p=1" SALT HASH,
        "$argon2id$v=19$m=18446744073709551624,t=1,p=1" SALT HASH,
        "$argon2id$v=19$m=8,t=4294967297,p=1" SALT HASH, "$argon2id$v=19$m=8,t=1,p=4294967297" SALT HASH,
    };
    for (size_t i = 0; i < N(bad); i++) {
        CHECK(parse_str(bad[i]) == AUTH_EFORMAT);
        if (parse_str(bad[i]) != AUTH_EFORMAT) fprintf(stderr, "  accepted or odd: %s\n", bad[i]);
    }
    CHECK(parse_str("$argon2id$v=19$m=8,t=1,p=1" SALT HASH) == AUTH_OK);
}

static void limits(void) {
    static const struct { uint32_t m, t, p; int want; } c[] = {
        { 131072, 4, 1, AUTH_OK }, { 131073, 1, 1, AUTH_ELIMIT }, { 131072, 5, 1, AUTH_ELIMIT },
        { 32768, 16, 1, AUTH_OK }, { 32769, 16, 1, AUTH_ELIMIT }, { 1024, 17, 1, AUTH_ELIMIT },
        { 128, 1, 16, AUTH_OK }, { 1024, 1, 17, AUTH_ELIMIT }, { 127, 1, 16, AUTH_ELIMIT },
        { 8, 1, 1, AUTH_OK }, { 7, 1, 1, AUTH_ELIMIT }, { 0, 1, 1, AUTH_ELIMIT }, { 8, 0, 1, AUTH_ELIMIT },
        { 8, 1, 0, AUTH_ELIMIT }, { UINT32_MAX, UINT32_MAX, UINT32_MAX, AUTH_ELIMIT },
        { 65536, 3, 4, AUTH_OK }, { 19456, 2, 1, AUTH_OK } };
    char s[256], buf[AUTH_PHC_MAX];
    size_t len;
    for (size_t i = 0; i < N(c); i++) {
        struct auth_phc h = { .cost = { c[i].m, c[i].t, c[i].p }, .saltlen = 16, .hashlen = 32 };
        snprintf(s, sizeof s, "$argon2id$v=19$m=%u,t=%u,p=%u" SALT HASH, c[i].m, c[i].t, c[i].p);
        CHECK(parse_str(s) == c[i].want);
        CHECK(auth_phc_format(&h, buf, sizeof buf, &len) == c[i].want);   /* never write what can't be read */
    }
    /* salt 8..48 bytes, hash 12..64 */
    for (unsigned sl = 0; sl <= 50; sl++)
        for (unsigned hl = 0; hl <= 66; hl++) {
            uint8_t raw[70];
            for (int i = 0; i < 70; i++) raw[i] = (uint8_t)rnd(256);
            size_t at = (size_t)snprintf(s, sizeof s, "$argon2id$v=19$m=8,t=1,p=1$");
            CHECK(auth_b64_encode(raw, sl, s + at, sizeof s - at, &len) == AUTH_OK);
            at += len;
            s[at++] = '$';
            CHECK(auth_b64_encode(raw, hl, s + at, sizeof s - at, &len) == AUTH_OK);
            at += len;
            struct auth_phc h;
            int good = sl >= 8 && sl <= 48 && hl >= 12 && hl <= 64;
            CHECK(parse(s, at, &h) == (good ? AUTH_OK : AUTH_EFORMAT));
            struct auth_phc g = { .cost = { 8, 1, 1 }, .saltlen = (uint8_t)sl, .hashlen = (uint8_t)hl };
            if (good) {
                CHECK(h.saltlen == sl && h.hashlen == hl && !memcmp(h.salt, raw, sl) && !memcmp(h.hash, raw, hl));
                CHECK(auth_phc_format(&h, buf, sizeof buf, &len) == AUTH_OK && len == at && !memcmp(buf, s, at));
            } else CHECK(auth_phc_format(&g, buf, sizeof buf, &len) == AUTH_EFORMAT);
        }
    /* the longest string of all fits the promised size */
    struct auth_phc h = { .cost = { 131072, 4, 16 }, .saltlen = 48, .hashlen = 64 };
    CHECK(auth_phc_format(&h, buf, AUTH_PHC_MAX, &len) == AUTH_OK);
}

static void base64(void) {
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const struct { const char *raw, *b64; } rfc4648[] = {   /* its section 10, without '=' */
        { "", "" }, { "f", "Zg" }, { "fo", "Zm8" }, { "foo", "Zm9v" }, { "foob", "Zm9vYg" },
        { "fooba", "Zm9vYmE" }, { "foobar", "Zm9vYmFy" } };
    char buf[400], back[300];
    size_t len;
    for (size_t i = 0; i < N(rfc4648); i++) {
        CHECK(auth_b64_encode(rfc4648[i].raw, i, buf, sizeof buf, &len) == AUTH_OK);
        CHECK(len == strlen(rfc4648[i].b64) && !memcmp(buf, rfc4648[i].b64, len));
    }
    /* every value of a character, both ways, in every place of a group */
    for (int c = 0; c < 256; c++) {
        const char *at = c ? strchr(set, c) : NULL;
        for (int place = 0; place < 4; place++) {
            char s[4] = { 'A', 'A', 'A', 'A' };
            s[place] = (char)c;
            int r = auth_b64_decode(s, 4, back, 3, &len);
            CHECK(r == (at ? AUTH_OK : AUTH_EFORMAT));
            if (!at) continue;
            uint32_t want = (uint32_t)(at - set) << (18 - 6 * place);
            CHECK(len == 3 && (uint8_t)back[0] == want >> 16 && (uint8_t)back[1] == (want >> 8 & 255) &&
                  (uint8_t)back[2] == (want & 255));
            CHECK(auth_b64_encode(back, 3, buf, 4, &len) == AUTH_OK && len == 4 && !memcmp(buf, s, 4));
        }
    }
    /* all two- and three-character ends: exactly one spelling each */
    int two = 0, three = 0;
    for (int i = 0; i < 64; i++)
        for (int j = 0; j < 64; j++) {
            char s[3] = { set[i], set[j], 'A' };
            two += auth_b64_decode(s, 2, back, 1, &len) == AUTH_OK;
            char u[3] = { 'A', set[i], set[j] };
            three += auth_b64_decode(u, 3, back, 2, &len) == AUTH_OK;
        }
    CHECK(two == 256 && three == 1024);
    CHECK(auth_b64_decode("A", 1, back, 9, &len) == AUTH_EFORMAT);
    CHECK(auth_b64_decode("AAAAA", 5, back, 9, &len) == AUTH_EFORMAT);
    CHECK(auth_b64_decode("AAAA", 4, back, 2, &len) == AUTH_ESPACE);
    CHECK(auth_b64_encode("abc", 3, buf, 3, &len) == AUTH_ESPACE);
    for (int i = 0; i < 2000; i++) {
        uint8_t raw[200];
        size_t n = rnd(200), m = 0;
        for (size_t j = 0; j < n; j++) raw[j] = (uint8_t)rnd(256);
        CHECK(auth_b64_encode(raw, n, buf, sizeof buf, &len) == AUTH_OK && len == (n * 4 + 2) / 3);
        CHECK(auth_b64_decode(buf, len, back, n, &m) == AUTH_OK && m == n && !memcmp(raw, back, n));
    }
}

int main(void) {
    the_example();
    refused();
    limits();
    base64();
    CHECK_DONE("test_auth_phc");
}
