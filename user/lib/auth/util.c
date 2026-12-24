/* c2o-auth: wiping, comparing, and the text helpers that the three formats
 * share. Our own code. */
#include "internal.h"

void auth_wipe(void *p, size_t n) {
    if (!n) return;
    memset(p, 0, n);
    /* Tells the compiler that something unseen reads the memory now, so the
     * memset has to happen. */
    __asm__ volatile("" : : "r"(p) : "memory");
}

int auth_equal(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    uint32_t diff = 0;
    for (size_t i = 0; i < n; i++) diff = auth_i_opaque(diff | (uint32_t)(x[i] ^ y[i]));
    return (int)(auth_i_opaque(diff - 1) >> 31);   /* diff is at most 255 */
}

/* ---- writing ---- */
void auth_i_putc(struct auth_out *o, char c) {
    if (o->n < o->cap) o->p[o->n] = c;
    o->n++;
}
void auth_i_putn(struct auth_out *o, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) auth_i_putc(o, s[i]);
}
void auth_i_puts(struct auth_out *o, const char *s) { auth_i_putn(o, s, auth_i_strlen(s)); }

void auth_i_dec(struct auth_out *o, uint64_t v) {
    char d[20];
    size_t n = sizeof d;
    do d[--n] = (char)('0' + v % 10); while (v /= 10);
    auth_i_putn(o, d + n, sizeof d - n);
}

static const char lower[] = "0123456789abcdef", upper[] = "0123456789ABCDEF";
void auth_i_hex(struct auth_out *o, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        auth_i_putc(o, lower[b[i] >> 4]);
        auth_i_putc(o, lower[b[i] & 15]);
    }
}

static int plain(uint8_t c) { return c > ' ' && c < 0x7F && c != '%'; }
void auth_i_escape(struct auth_out *o, const void *data, size_t n) {
    const uint8_t *b = data;
    for (size_t i = 0; i < n; i++) {
        if (plain(b[i])) {
            auth_i_putc(o, (char)b[i]);
            continue;
        }
        auth_i_putc(o, '%');
        auth_i_putc(o, upper[b[i] >> 4]);
        auth_i_putc(o, upper[b[i] & 15]);
    }
}

/* ---- reading ---- */
static int digit(const char *set, char c) {
    for (int i = 0; i < 16; i++)
        if (set[i] == c) return i;
    return -1;
}

int auth_i_undec(const char *s, size_t n, uint64_t max, uint64_t *v) {
    uint64_t x = 0;
    if (!n || (n > 1 && s[0] == '0')) return AUTH_EFORMAT;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return AUTH_EFORMAT;
        uint64_t d = (uint64_t)(s[i] - '0');
        if (x > (max - d) / 10) return AUTH_EFORMAT;   /* every max here is above 9 */
        x = x * 10 + d;
    }
    *v = x;
    return AUTH_OK;
}

int auth_i_unhex(const char *s, size_t n, uint8_t *b, size_t nb) {
    if (n != 2 * nb) return AUTH_EFORMAT;
    for (size_t i = 0; i < nb; i++) {
        int hi = digit(lower, s[2 * i]), lo = digit(lower, s[2 * i + 1]);
        if (hi < 0 || lo < 0) return AUTH_EFORMAT;
        b[i] = (uint8_t)(hi << 4 | lo);
    }
    return AUTH_OK;
}

/* buf may be NULL to check the spelling only (cap is then ignored). */
int auth_i_unescape(const char *s, size_t n, void *buf, size_t cap, size_t *len) {
    uint8_t *b = buf;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c == '%') {
            if (n - i < 3) return AUTH_EFORMAT;
            int hi = digit(upper, s[i + 1]), lo = digit(upper, s[i + 2]);
            if (hi < 0 || lo < 0) return AUTH_EFORMAT;
            c = (uint8_t)(hi << 4 | lo);
            if (plain(c)) return AUTH_EFORMAT;          /* it has a shorter spelling */
            i += 2;
        } else if (!plain(c)) return AUTH_EFORMAT;
        if (b) {
            if (o >= cap) return AUTH_ESPACE;
            b[o] = c;
        }
        o++;
    }
    *len = o;
    return AUTH_OK;
}

int auth_i_skip(struct auth_in *in, const char *s) {
    size_t n = auth_i_strlen(s);
    if ((size_t)(in->end - in->p) < n || !auth_i_same(in->p, n, s, n)) return 0;
    in->p += n;
    return 1;
}

struct auth_span auth_i_until(struct auth_in *in, char stop) {
    struct auth_span s = { in->p, 0 };
    while (in->p < in->end && *in->p != stop) in->p++;
    s.n = (size_t)(in->p - s.p);
    return s;
}

int auth_i_line(struct auth_in *in, struct auth_span *line, int *whole) {
    if (in->p == in->end) return 0;
    *line = auth_i_until(in, '\n');
    *whole = in->p < in->end;
    in->p += *whole;
    return 1;
}

size_t auth_i_strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int auth_i_same(const char *a, size_t na, const char *b, size_t nb) {
    if (na != nb) return 0;
    for (size_t i = 0; i < na; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* The well-formed ranges are those of the Unicode Standard, chapter 3. */
size_t auth_i_utf8(const char *s, size_t n, uint32_t *cp) {
    const uint8_t *b = (const uint8_t *)s;
    if (!n) return 0;
    uint32_t c = b[0], least;
    size_t len;
    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0) { len = 2; c &= 0x1F; least = 0x80; }
    else if ((c & 0xF0) == 0xE0) { len = 3; c &= 0x0F; least = 0x800; }
    else if ((c & 0xF8) == 0xF0) { len = 4; c &= 0x07; least = 0x10000; }
    else return 0;
    if (n < len) return 0;
    for (size_t i = 1; i < len; i++) {
        if ((b[i] & 0xC0) != 0x80) return 0;
        c = c << 6 | (b[i] & 0x3Fu);
    }
    if (c < least || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return 0;
    *cp = c;
    return len;
}
