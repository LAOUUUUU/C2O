/* PHC strings for argon2id and unpadded base64. Our own code, written from
 * the PHC string format (c2sp.org/phc-strings): its grammar, its B64 and
 * decimal encodings and its limits for Argon2. Of the freedom it gives a
 * reader, this one takes none: a record has one spelling.
 *
 * Salts and hashes go through base64 without a branch or a table lookup
 * that depends on them. */
#include "internal.h"

/* All ones when lo <= c <= hi, else 0; every value is below 2^16. */
static uint32_t within(uint32_t c, uint32_t lo, uint32_t hi) {
    return auth_i_opaque(((c - lo) | (hi - c)) >> 31) - 1;
}

static char letter(uint32_t v) {   /* 0..63 */
    uint32_t c = (within(v, 0, 25) & (v + 'A')) | (within(v, 26, 51) & (v - 26 + 'a')) |
                 (within(v, 52, 61) & (v - 52 + '0')) | (within(v, 62, 62) & '+') | (within(v, 63, 63) & '/');
    return (char)c;
}

static uint32_t value(char ch) {   /* 0..63, or 127 when it is none of them */
    uint32_t c = (uint8_t)ch;
    uint32_t v = (within(c, 'A', 'Z') & (c - 'A' + 1)) | (within(c, 'a', 'z') & (c - 'a' + 27)) |
                 (within(c, '0', '9') & (c - '0' + 53)) | (within(c, '+', '+') & 63) | (within(c, '/', '/') & 64);
    return (v - 1) & 127;
}

int auth_b64_encode(const void *data, size_t n, char *buf, size_t cap, size_t *len) {
    const uint8_t *b = data;
    size_t need = n / 3 * 4 + (n % 3 ? n % 3 + 1 : 0), o = 0;
    *len = 0;
    if (cap < need) return AUTH_ESPACE;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t x = (uint32_t)b[i] << 16;
        if (i + 1 < n) x |= (uint32_t)b[i + 1] << 8;
        if (i + 2 < n) x |= b[i + 2];
        for (int k = 18; k >= 0 && o < need; k -= 6) buf[o++] = letter(x >> k & 63);
    }
    *len = need;
    return AUTH_OK;
}

int auth_b64_decode(const char *s, size_t n, void *buf, size_t cap, size_t *len) {
    uint8_t *b = buf;
    size_t need = n / 4 * 3 + (n % 4 ? n % 4 - 1 : 0), o = 0;
    uint32_t bad = 0;
    *len = 0;
    if (n % 4 == 1) return AUTH_EFORMAT;
    if (cap < need) return AUTH_ESPACE;
    for (size_t i = 0; i < n; i += 4) {
        uint32_t x = 0;
        for (size_t k = 0; k < 4; k++) {
            uint32_t v = i + k < n ? value(s[i + k]) : 0;
            bad |= v & 64;
            x = x << 6 | (v & 63);
        }
        size_t left = need - o < 3 ? need - o : 3;
        for (size_t k = 0; k < left; k++) b[o++] = (uint8_t)(x >> (16 - 8 * k));
        bad |= x & (0xFFFFFFu >> 8 * left);   /* bits that belong to no byte */
    }
    if (bad) {
        auth_wipe(b, need);
        return AUTH_EFORMAT;
    }
    *len = need;
    return AUTH_OK;
}

static int cost_ok(const struct auth_params *c) {
    return auth_argon2_blocks(c) && c->m <= AUTH_M_MAX && c->t <= AUTH_T_MAX && c->p <= AUTH_P_MAX &&
           c->m * c->t <= AUTH_WORK_MAX;
}

static int number(struct auth_in *in, char stop, uint32_t *v) {
    struct auth_span s = auth_i_until(in, stop);
    uint64_t x;
    if (auth_i_undec(s.p, s.n, UINT32_MAX, &x)) return 0;
    *v = (uint32_t)x;
    return 1;
}

static int bytes(struct auth_in *in, uint8_t *b, size_t min, size_t max, uint8_t *n) {
    struct auth_span s = auth_i_until(in, '$');
    size_t len;
    if (auth_b64_decode(s.p, s.n, b, max, &len) || len < min) return 0;
    *n = (uint8_t)len;
    return 1;
}

int auth_phc_parse(const char *s, size_t n, struct auth_phc *h) {
    struct auth_in in = { s, s + n };
    memset(h, 0, sizeof *h);
    int r = AUTH_EFORMAT;
    if (auth_i_skip(&in, "$argon2id$v=19$m=") && number(&in, ',', &h->cost.m) &&
        auth_i_skip(&in, ",t=") && number(&in, ',', &h->cost.t) &&
        auth_i_skip(&in, ",p=") && number(&in, '$', &h->cost.p) &&
        auth_i_skip(&in, "$") && bytes(&in, h->salt, AUTH_SALT_MIN, AUTH_SALT_MAX, &h->saltlen) &&
        auth_i_skip(&in, "$") && bytes(&in, h->hash, AUTH_HASH_MIN, AUTH_HASH_MAX, &h->hashlen) &&
        in.p == in.end)
        r = cost_ok(&h->cost) ? AUTH_OK : AUTH_ELIMIT;
    if (r) auth_wipe(h, sizeof *h);
    return r;
}

int auth_phc_format(const struct auth_phc *h, char *buf, size_t cap, size_t *len) {
    struct auth_out o = { buf, cap, 0 };
    char b64[(AUTH_HASH_MAX * 4 + 2) / 3];
    size_t n;
    *len = 0;
    if (h->saltlen < AUTH_SALT_MIN || h->saltlen > AUTH_SALT_MAX || h->hashlen < AUTH_HASH_MIN || h->hashlen > AUTH_HASH_MAX)
        return AUTH_EFORMAT;
    if (!cost_ok(&h->cost)) return AUTH_ELIMIT;
    auth_i_puts(&o, "$argon2id$v=19$m=");
    auth_i_dec(&o, h->cost.m);
    auth_i_puts(&o, ",t=");
    auth_i_dec(&o, h->cost.t);
    auth_i_puts(&o, ",p=");
    auth_i_dec(&o, h->cost.p);
    auth_i_putc(&o, '$');
    auth_b64_encode(h->salt, h->saltlen, b64, sizeof b64, &n);
    auth_i_putn(&o, b64, n);
    auth_i_putc(&o, '$');
    auth_b64_encode(h->hash, h->hashlen, b64, sizeof b64, &n);
    auth_i_putn(&o, b64, n);
    auth_wipe(b64, sizeof b64);
    if (o.n > cap) return AUTH_ESPACE;
    *len = o.n;
    return AUTH_OK;
}
