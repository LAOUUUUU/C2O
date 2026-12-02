/* libSystem v0 (Mac track M2): printf-style formatting and the snprintf
 * family. Our own code.
 *
 * Where the knowledge comes from: the C standard and POSIX for the format
 * language; the public macOS SDK headers for names, prototypes and the
 * fortify (_chk) variants; and behaviour observed by running small programs
 * on macOS (what %p prints for NULL, "(null)" for a NULL %s, how %a
 * normalises and rounds, that NaN never gets a sign, which odd formats are
 * accepted). No code from any other C library was read or copied.
 *
 * Floating point is exact. A double is m * 2^e. We turn it into a big
 * integer (m * 2^e, or m * 5^k when e < 0, which is m / 2^k scaled by
 * 10^k), write that integer in decimal with 32-bit limbs, and round the
 * exact digit string (ties to even, as macOS does for %f %e %g). Nothing is
 * approximated, so any precision is right, and digits beyond the exact
 * expansion are zeros. %a is exact too; macOS rounds the hex digit string in
 * its own way (see emit_hex) and we match it.
 *
 * Choices, written down:
 *  - Wide %lc and %ls (and %C, %S): code points below 256 are written as one
 *    byte each (what macOS does in the C locale); a larger code point makes
 *    the call fail with -1 and errno EILSEQ (92).
 *  - Positional arguments (%2$d, %1$*2$d) are supported, up to 64 arguments.
 *    A conversion without n$ takes the argument after the last n$ used, as
 *    macOS does. An index of 0 or above 64 fails with EINVAL.
 *  - An unknown conversion letter prints just that letter. A lone % at the
 *    end of the format ends the output.
 *  - long double is double (Apple arm64), so %Lf reads a double.
 *  - No static state at all here, so nothing in this file needs a lock. */
#include "ls.h"

#define LS_EILSEQ 92
#define INT_MAX_ 0x7fffffff
#define NPOS 64

enum { K_INT, K_LONG, K_DBL };
enum { LEN_NONE, LEN_HH, LEN_H, LEN_L, LEN_LL };
#define F_LEFT 1
#define F_PLUS 2
#define F_SPACE 4
#define F_ALT 8
#define F_ZERO 16

/* ---- output: batches bytes, counts them, stops on error ---- */
struct out {
    ls_sink put;
    void *ctx;
    size_t len;
    unsigned long long total;
    int stopped;                          /* the sink said stop */
    int err;                              /* errno to fail with, 0 for none */
    const char *fmt;                      /* the whole format (the %n rule) */
    char buf[256];
};

static void out_flush(struct out *o) {
    if (o->len && !o->stopped && o->put(o->ctx, o->buf, o->len) < 0) o->stopped = 1;
    o->len = 0;
}

static void out_add(struct out *o, const char *s, size_t n) {
    if (o->stopped || o->err || n == 0) return;
    if (o->total + n > INT_MAX_) {
        o->err = LS_EOVERFLOW;
        return;
    }
    o->total += n;
    while (n) {
        size_t room = sizeof o->buf - o->len, k = n < room ? n : room;
        for (size_t i = 0; i < k; i++) o->buf[o->len + i] = s[i];
        o->len += k;
        s += k;
        n -= k;
        if (o->len == sizeof o->buf) out_flush(o);
        if (o->stopped) return;
    }
}

static void out_rep(struct out *o, char c, unsigned long long n) {
    if (o->stopped || o->err || n == 0) return;
    if (o->total + n > INT_MAX_) {
        o->err = LS_EOVERFLOW;
        return;
    }
    o->total += n;
    while (n) {
        size_t room = sizeof o->buf - o->len;
        size_t k = n < room ? (size_t)n : room;
        for (size_t i = 0; i < k; i++) o->buf[o->len + i] = c;
        o->len += k;
        n -= k;
        if (o->len == sizeof o->buf) out_flush(o);
        if (o->stopped) return;
    }
}

struct spec {
    int flags;
    long long width;
    long long prec;                       /* -1 = none */
    int len;
    char conv;
};

/* Pad, prefix and zero-fill in front of a body of blen bytes; returns the
 * number of spaces to write after the body (left-justified fields). */
static unsigned long long emit_head(struct out *o, const struct spec *sp, const char *pre, size_t plen,
                                    unsigned long long zeros, unsigned long long blen, int zero_ok) {
    unsigned long long total = plen + zeros + blen;
    unsigned long long pad = sp->width > (long long)total ? (unsigned long long)sp->width - total : 0;
    if (sp->flags & F_LEFT) {
        out_add(o, pre, plen);
        out_rep(o, '0', zeros);
        return pad;
    }
    if ((sp->flags & F_ZERO) && zero_ok) {
        zeros += pad;
        pad = 0;
    }
    out_rep(o, ' ', pad);
    out_add(o, pre, plen);
    out_rep(o, '0', zeros);
    return 0;
}

static void emit_field(struct out *o, const struct spec *sp, const char *pre, size_t plen, unsigned long long zeros,
                       const char *body, size_t blen, int zero_ok) {
    unsigned long long tail = emit_head(o, sp, pre, plen, zeros, blen, zero_ok);
    out_add(o, body, blen);
    out_rep(o, ' ', tail);
}

/* ---- exact decimal digits of a double ---- */
struct fnum {
    char d[800];                          /* digits, no trailing zeros */
    int n;                                /* how many; 0 means the value is zero */
    int dp;                               /* value = 0.d0d1d2... * 10^dp (dp = 1 for zero) */
};

/* The decimal digits of m * 2^e (m != 0). Own frame: limbs and digits. */
static __attribute__((noinline)) void dbl_digits(uint64_t m, int e, struct fnum *f) {
    uint32_t big[84];
    int len = 0, k = 0;
    while ((m & 1) == 0) {
        m >>= 1;
        e++;
    }
    big[0] = (uint32_t)m;
    big[1] = (uint32_t)(m >> 32);
    len = big[1] ? 2 : 1;
    if (e > 0) {
        int ls = e / 32, bs = e % 32;
        for (int i = len - 1; i >= 0; i--) big[i + ls] = big[i];
        for (int i = 0; i < ls; i++) big[i] = 0;
        len += ls;
        if (bs) {
            uint32_t carry = 0;
            for (int i = ls; i < len; i++) {
                uint32_t v = big[i];
                big[i] = (v << bs) | carry;
                carry = v >> (32 - bs);
            }
            if (carry) big[len++] = carry;
        }
    } else if (e < 0) {
        k = -e;
        for (int left = k; left > 0;) {
            int step = left > 13 ? 13 : left;
            uint32_t mul = 1;
            for (int i = 0; i < step; i++) mul *= 5;
            uint64_t carry = 0;
            for (int i = 0; i < len; i++) {
                uint64_t v = (uint64_t)big[i] * mul + carry;
                big[i] = (uint32_t)v;
                carry = v >> 32;
            }
            if (carry) big[len++] = (uint32_t)carry;
            left -= step;
        }
    }
    /* Write the integer in decimal, nine digits per division by 10^9. */
    char tmp[800];
    int pos = (int)sizeof tmp;
    while (len > 0) {
        uint64_t rem = 0;
        for (int i = len - 1; i >= 0; i--) {
            uint64_t cur = (rem << 32) | big[i];
            big[i] = (uint32_t)(cur / 1000000000u);
            rem = cur % 1000000000u;
        }
        while (len > 0 && big[len - 1] == 0) len--;
        for (int i = 0; i < 9; i++) {
            tmp[--pos] = (char)('0' + rem % 10);
            rem /= 10;
            if (len == 0 && rem == 0) break;
        }
    }
    int total = (int)sizeof tmp - pos;
    f->dp = total - k;
    int n = total;
    while (n > 0 && tmp[pos + n - 1] == '0') n--;
    for (int i = 0; i < n; i++) f->d[i] = tmp[pos + i];
    f->n = n;
}

/* Keep the first cut digits of f, rounding to nearest, ties to even
 * (the digits are exact, so a tie is exactly "5" and nothing after it).
 * Returns 1 for an exact tie that went down (%g needs to know, see there). */
static int fround(struct fnum *f, long long cut) {
    if (f->n == 0 || cut >= f->n) return 0;
    if (cut < 0) {
        f->n = 0;
        f->dp = 1;
        return 0;
    }
    int c = (int)cut, dgt = f->d[c] - '0', up, tie_down = 0;
    if (dgt != 5) up = dgt > 5;
    else if (f->n > c + 1) up = 1;
    else {
        up = c > 0 && ((f->d[c - 1] - '0') & 1);
        tie_down = !up;
    }
    f->n = c;
    if (up) {
        int i = c - 1;
        while (i >= 0 && f->d[i] == '9') i--;
        if (i < 0) {
            f->d[0] = '1';
            f->n = 1;
            f->dp++;
        } else {
            f->d[i]++;
            f->n = i + 1;
        }
    } else {
        while (f->n > 0 && f->d[f->n - 1] == '0') f->n--;
    }
    if (f->n == 0) f->dp = 1;
    return tie_down;
}

/* Digits of f at indexes from .. from+count-1; outside 0..n-1 they are zeros. */
static void out_digits(struct out *o, const struct fnum *f, long long from, long long count) {
    if (count <= 0) return;
    if (from < 0) {
        long long z = -from < count ? -from : count;
        out_rep(o, '0', (unsigned long long)z);
        from += z;
        count -= z;
    }
    if (count > 0 && from < f->n) {
        long long k = f->n - from < count ? f->n - from : count;
        out_add(o, f->d + from, (size_t)k);
        from += k;
        count -= k;
    }
    out_rep(o, '0', (unsigned long long)count);
}

static size_t put_exp(char *b, int ex, char e_char, int mindig) {      /* "e+05" style */
    size_t n = 0;
    b[n++] = e_char;
    b[n++] = ex < 0 ? '-' : '+';
    unsigned u = (unsigned)(ex < 0 ? -ex : ex);
    char t[8];
    int k = 0;
    do t[k++] = (char)('0' + u % 10); while (u /= 10);
    while (k < mindig) t[k++] = '0';
    while (k) b[n++] = t[--k];
    return n;
}

static void emit_fixed(struct out *o, const struct spec *sp, const char *pre, size_t pl, const struct fnum *f,
                       long long prec, int point) {
    long long intlen = f->dp > 0 ? f->dp : 1;
    unsigned long long blen = (unsigned long long)intlen + (unsigned long long)(point ? 1 : 0) + (unsigned long long)prec;
    unsigned long long tail = emit_head(o, sp, pre, pl, 0, blen, 1);
    if (f->dp > 0) out_digits(o, f, 0, f->dp);
    else out_add(o, "0", 1);
    if (point) out_add(o, ".", 1);
    out_digits(o, f, f->dp, prec);
    out_rep(o, ' ', tail);
}

static void emit_exp(struct out *o, const struct spec *sp, const char *pre, size_t pl, const struct fnum *f,
                     long long prec, int point, char e_char) {
    char eb[16];
    size_t el = put_exp(eb, f->n ? f->dp - 1 : 0, e_char, 2);
    unsigned long long blen = 1 + (unsigned long long)(point ? 1 : 0) + (unsigned long long)prec + el;
    unsigned long long tail = emit_head(o, sp, pre, pl, 0, blen, 1);
    out_add(o, f->n ? f->d : "0", 1);
    if (point) out_add(o, ".", 1);
    out_digits(o, f, 1, prec);
    out_add(o, eb, el);
    out_rep(o, ' ', tail);
}

/* ---- hex floats ---- */
/* macOS rounds the hex digits oddly, and we match it: look at the first
 * dropped digit; above 8 rounds up, below 8 rounds down; exactly 8 rounds
 * up only when the second dropped digit is odd (so exact ties go down, and
 * anything past the second dropped digit is ignored). A carry out of the
 * first digit makes it 2 and is not renormalised ("0x2.0p+0"). */
static void emit_hex(struct out *o, const struct spec *sp, char sign, int upper, uint64_t fr, int ex) {
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int lead = 1, e2;
    if (ex == 0 && fr == 0) {
        lead = 0;
        e2 = 0;
    } else if (ex == 0) {                 /* subnormal: normalise so the leading digit is 1 */
        int b = 51;
        while (!((fr >> b) & 1)) b--;
        fr = (fr << (52 - b)) & (((uint64_t)1 << 52) - 1);
        e2 = -1022 - (52 - b);
    } else {
        e2 = ex - 1023;
    }
    long long prec = sp->prec;
    if (prec >= 0 && prec < 13 && lead) {
        int drop = (13 - (int)prec) * 4;
        uint64_t rem = fr & (((uint64_t)1 << drop) - 1);
        unsigned d1 = (unsigned)(rem >> (drop - 4)) & 15;
        unsigned d2 = drop >= 8 ? (unsigned)(rem >> (drop - 8)) & 15 : 0;
        fr = (fr >> drop) << drop;
        if (d1 > 8 || (d1 == 8 && (d2 & 1))) {
            fr += (uint64_t)1 << drop;
            if (fr >> 52) {
                lead++;
                fr = 0;
            }
        }
    }
    char hd[13];
    for (int i = 0; i < 13; i++) hd[i] = dig[(fr >> (48 - 4 * i)) & 15];
    long long nd;
    if (prec < 0) {
        nd = 13;
        while (nd > 0 && hd[nd - 1] == '0') nd--;
    } else {
        nd = prec;
    }
    int point = nd > 0 || (sp->flags & F_ALT);
    char pre[4];
    size_t pl = 0;
    if (sign) pre[pl++] = sign;
    pre[pl++] = '0';
    pre[pl++] = upper ? 'X' : 'x';
    char eb[16];
    size_t el = put_exp(eb, e2, upper ? 'P' : 'p', 1);
    unsigned long long blen = 1 + (unsigned long long)(point ? 1 : 0) + (unsigned long long)nd + el;
    unsigned long long tail = emit_head(o, sp, pre, pl, 0, blen, 1);
    char lc = (char)('0' + lead);
    out_add(o, &lc, 1);
    if (point) out_add(o, ".", 1);
    out_add(o, hd, (size_t)(nd < 13 ? nd : 13));
    if (nd > 13) out_rep(o, '0', (unsigned long long)(nd - 13));
    out_add(o, eb, el);
    out_rep(o, ' ', tail);
}

static void fmt_float(struct out *o, const struct spec *sp, double d) {
    union { double d; uint64_t u; } cv;
    cv.d = d;
    uint64_t bits = cv.u;
    int neg = (int)(bits >> 63), ex = (int)((bits >> 52) & 0x7ff);
    uint64_t fr = bits & (((uint64_t)1 << 52) - 1);
    char c = sp->conv;
    int upper = c == 'F' || c == 'E' || c == 'G' || c == 'A';
    char sign = neg ? '-' : (sp->flags & F_PLUS) ? '+' : (sp->flags & F_SPACE) ? ' ' : 0;
    char pre[1];
    size_t pl = 0;
    if (ex == 0x7ff) {                    /* inf and nan: spaces only; nan never has a sign */
        if (fr == 0 && sign) pre[pl++] = sign;
        const char *body = fr ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
        emit_field(o, sp, pre, pl, 0, body, 3, 0);
        return;
    }
    if (c == 'a' || c == 'A') {
        emit_hex(o, sp, sign, upper, fr, ex);
        return;
    }
    struct fnum f;
    if (ex == 0 && fr == 0) {
        f.n = 0;
        f.dp = 1;
    } else if (ex == 0) {
        dbl_digits(fr, -1074, &f);
    } else {
        dbl_digits(fr | ((uint64_t)1 << 52), ex - 1075, &f);
    }
    if (sign) pre[pl++] = sign;
    long long prec = sp->prec < 0 ? 6 : sp->prec;
    int alt = (sp->flags & F_ALT) != 0;
    char lc = upper ? (char)(c + 32) : c;
    if (lc == 'f') {
        fround(&f, (long long)f.dp + prec);
        emit_fixed(o, sp, pre, pl, &f, prec, prec > 0 || alt);
    } else if (lc == 'e') {
        fround(&f, prec + 1);
        emit_exp(o, sp, pre, pl, &f, prec, prec > 0 || alt, upper ? 'E' : 'e');
    } else {                              /* g */
        long long p = prec == 0 ? 1 : prec;
        int tie_down = fround(&f, p);
        long long x = f.dp - 1;
        if (x < -4 || x >= p) {
            long long ep = p - 1;
            /* macOS quirk, matched: in the e style, an exact tie rounded down
             * keeps its trailing zeros ("1.00e+10" for %.3g of 1.005e10),
             * while every other rounding strips them. Observed only for
             * values below 1e15 (only integers can show it). */
            if (!alt && !(tie_down && f.dp <= 15)) ep = f.n > 1 ? f.n - 1 : 0;
            emit_exp(o, sp, pre, pl, &f, ep, ep > 0 || alt, upper ? 'E' : 'e');
        } else {
            long long fp = p - f.dp;
            if (!alt) fp = f.n > f.dp ? f.n - f.dp : 0;
            emit_fixed(o, sp, pre, pl, &f, fp, fp > 0 || alt);
        }
    }
}

/* ---- arguments ---- */
struct st {
    va_list ap;
    int mode;                             /* 0 sequential, 1 dry run (collect types), 2 positional */
    int used_pos;
    int nextidx;
    int maxidx;
    int err;
    uint8_t kinds[NPOS + 1];
    uint64_t vals[NPOS + 1];
};

static uint64_t getarg(struct st *s, int idx, int kind) {
    if (s->mode == 0) {
        if (kind == K_INT) return (uint64_t)(int64_t)va_arg(s->ap, int);
        if (kind == K_LONG) return (uint64_t)va_arg(s->ap, unsigned long long);
        union { double d; uint64_t u; } cv;
        cv.d = va_arg(s->ap, double);
        return cv.u;
    }
    int i = idx ? idx : s->nextidx++;
    if (i < 1 || i > NPOS) {
        s->err = LS_EINVAL;
        return 0;
    }
    if (s->mode == 1) {
        if (!s->kinds[i]) s->kinds[i] = (uint8_t)(kind + 1);
        if (i > s->maxidx) s->maxidx = i;
        return 0;
    }
    return s->vals[i];
}

static int is_digit(char c) { return c >= '0' && c <= '9'; }

/* Parse "digits$" at *pp; returns the index (and moves *pp) or 0. */
static int parse_pos(struct st *s, const char **pp) {
    const char *t = *pp;
    long n = 0;
    while (is_digit(*t) && n < 100000) n = n * 10 + (*t++ - '0');
    if (t == *pp || *t != '$') return 0;
    *pp = t + 1;
    s->used_pos = 1;
    if (n == 0) {
        s->err = LS_EINVAL;
        return 0;
    }
    return n > NPOS ? NPOS + 1 : (int)n;
}

static void fmt_str(struct out *o, const struct spec *sp, const char *str) {
    if (!str) str = "(null)";
    size_t n = 0;
    while ((sp->prec < 0 || (long long)n < sp->prec) && str[n]) n++;
    emit_field(o, sp, "", 0, 0, str, n, 1);
}

static void fmt_wstr(struct out *o, struct st *s, const struct spec *sp, const int32_t *w) {
    if (!w) {
        fmt_str(o, sp, "(null)");
        return;
    }
    size_t n = 0;
    while ((sp->prec < 0 || (long long)n < sp->prec) && w[n]) {
        if (w[n] < 0 || w[n] > 255) {
            s->err = LS_EILSEQ;
            return;
        }
        n++;
    }
    unsigned long long tail = emit_head(o, sp, "", 0, 0, n, 1);
    for (size_t i = 0; i < n;) {
        char t[64];
        size_t k = 0;
        while (k < sizeof t && i < n) t[k++] = (char)w[i++];
        out_add(o, t, k);
    }
    out_rep(o, ' ', tail);
}

static void fmt_int(struct out *o, const struct spec *sp, int idx, struct st *s) {
    char c = sp->conv;
    int sgn = c == 'd' || c == 'i';
    uint64_t v = getarg(s, idx, sp->len >= LEN_L ? K_LONG : K_INT);
    if (s->mode == 1) return;
    int neg = 0;
    if (sgn) {
        int64_t sv = (int64_t)v;
        if (sp->len == LEN_HH) sv = (signed char)sv;
        else if (sp->len == LEN_H) sv = (short)sv;
        else if (sp->len == LEN_NONE) sv = (int32_t)sv;
        neg = sv < 0;
        v = neg ? 0 - (uint64_t)sv : (uint64_t)sv;
    } else if (c != 'p') {
        if (sp->len == LEN_HH) v &= 0xff;
        else if (sp->len == LEN_H) v &= 0xffff;
        else if (sp->len == LEN_NONE) v &= 0xffffffffu;
    }
    unsigned base = c == 'o' ? 8 : (c == 'x' || c == 'X' || c == 'p') ? 16 : 10;
    const char *dig = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    char t[24];
    int pos = (int)sizeof t;
    uint64_t u = v;
    do {
        t[--pos] = dig[u % base];
        u /= base;
    } while (u);
    size_t nd = sizeof t - (size_t)pos;
    if (v == 0 && sp->prec == 0) nd = 0;
    unsigned long long zeros = sp->prec > (long long)nd ? (unsigned long long)sp->prec - nd : 0;
    char pre[3];
    size_t pl = 0;
    if (sgn) {
        if (neg) pre[pl++] = '-';
        else if (sp->flags & F_PLUS) pre[pl++] = '+';
        else if (sp->flags & F_SPACE) pre[pl++] = ' ';
    } else if (c == 'p' || ((c == 'x' || c == 'X') && (sp->flags & F_ALT) && v != 0)) {
        pre[pl++] = '0';
        pre[pl++] = c == 'X' ? 'X' : 'x';
    } else if (c == 'o' && (sp->flags & F_ALT) && zeros == 0 && (nd == 0 || t[pos] != '0')) {
        zeros = 1;
    }
    emit_field(o, sp, pre, pl, zeros, t + pos, nd, sp->prec < 0);
}

/* One pass over the format. mode 1 only collects argument types. */
static void run(struct out *o, struct st *s, const char *fmt) {
    const char *p = fmt;
    while (*p && !o->err && !o->stopped && !s->err) {
        if (*p != '%') {
            const char *q = p;
            while (*q && *q != '%') q++;
            if (s->mode != 1) out_add(o, p, (size_t)(q - p));
            p = q;
            continue;
        }
        const char *q = p + 1;
        if (!*q) break;
        struct spec sp = { 0, 0, -1, LEN_NONE, 0 };
        int idx = parse_pos(s, &q);
        if (idx) s->nextidx = idx + 1;
        for (;; q++) {
            if (*q == '-') sp.flags |= F_LEFT;
            else if (*q == '+') sp.flags |= F_PLUS;
            else if (*q == ' ') sp.flags |= F_SPACE;
            else if (*q == '#') sp.flags |= F_ALT;
            else if (*q == '0') sp.flags |= F_ZERO;
            else if (*q != '\'') break;
        }
        if (*q == '*') {
            q++;
            int wi = parse_pos(s, &q);
            int w = (int)(int32_t)getarg(s, wi, K_INT);
            if (w < 0) {
                sp.flags |= F_LEFT;
                sp.width = -(long long)w;
            } else {
                sp.width = w;
            }
        } else if (is_digit(*q)) {
            long long w = 0;
            while (is_digit(*q)) {
                if (w <= INT_MAX_) w = w * 10 + (*q - '0');
                q++;
            }
            if (w > INT_MAX_) {
                s->err = LS_EOVERFLOW;
                break;
            }
            sp.width = w;
        }
        if (*q == '.') {
            q++;
            if (*q == '*') {
                q++;
                int pi = parse_pos(s, &q);
                int pv = (int)(int32_t)getarg(s, pi, K_INT);
                sp.prec = pv < 0 ? -1 : pv;
            } else {
                long long pv = 0;
                while (is_digit(*q)) {
                    if (pv <= INT_MAX_) pv = pv * 10 + (*q - '0');
                    q++;
                }
                sp.prec = pv > INT_MAX_ ? -1 : pv;
            }
        }
        for (;; q++) {
            if (*q == 'h') sp.len = sp.len == LEN_H ? LEN_HH : LEN_H;
            else if (*q == 'l') sp.len = sp.len == LEN_L ? LEN_LL : LEN_L;
            else if (*q == 'j' || *q == 'z' || *q == 't' || *q == 'q' || *q == 'L') sp.len = LEN_LL;
            else break;
        }
        char c = *q;
        if (!c) break;
        p = q + 1;
        if (c == 'D' || c == 'U' || c == 'O') {
            sp.len = LEN_L;
            c = (char)(c + 32);
        } else if (c == 'C') {
            sp.len = LEN_L;
            c = 'c';
        } else if (c == 'S') {
            sp.len = LEN_L;
            c = 's';
        }
        sp.conv = c;
        int dry = s->mode == 1;
        switch (c) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X':
            fmt_int(o, &sp, idx, s);
            break;
        case 'p':
            sp.len = LEN_LL;
            sp.flags &= ~(F_PLUS | F_SPACE);
            fmt_int(o, &sp, idx, s);
            break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            union { double d; uint64_t u; } cv;
            cv.u = getarg(s, idx, K_DBL);
            if (!dry) fmt_float(o, &sp, cv.d);
            break;
        }
        case 'c': {
            int v = (int)(int32_t)getarg(s, idx, K_INT);
            if (dry) break;
            if (sp.len == LEN_L && (v < 0 || v > 255)) {
                s->err = LS_EILSEQ;
                break;
            }
            char ch = (char)v;
            emit_field(o, &sp, "", 0, 0, &ch, 1, 1);
            break;
        }
        case 's': {
            const void *ptr = (const void *)(uintptr_t)getarg(s, idx, K_LONG);
            if (dry) break;
            if (sp.len == LEN_L) fmt_wstr(o, s, &sp, (const int32_t *)ptr);
            else fmt_str(o, &sp, (const char *)ptr);
            break;
        }
        case 'n': {
            void *ptr = (void *)(uintptr_t)getarg(s, idx, K_LONG);
            if (dry) break;
            /* As macOS does: %n only from a format in read-only memory (a
             * literal), never one a program built at run time, which is how
             * format-string attacks write memory. */
            if (!__ls_readonly(o->fmt)) __ls_fatal("%n in a writable format string");
            if (!ptr) break;
            unsigned long long t = o->total;
            if (sp.len == LEN_HH) *(signed char *)ptr = (signed char)t;
            else if (sp.len == LEN_H) *(short *)ptr = (short)t;
            else if (sp.len >= LEN_L) *(long long *)ptr = (long long)t;
            else *(int *)ptr = (int)t;
            break;
        }
        case '%':
            if (!dry) emit_field(o, &sp, "", 0, 0, "%", 1, 1);
            break;
        default:
            if (!dry) out_add(o, &c, 1);
            break;
        }
    }
}

int __ls_vformat(ls_sink put, void *ctx, const char *fmt, va_list ap) {
    struct out o;
    struct st s;
    o.put = put;
    o.ctx = ctx;
    o.len = 0;
    o.total = 0;
    o.stopped = 0;
    o.err = 0;
    o.fmt = fmt;
    s.mode = 0;
    s.used_pos = 0;
    s.nextidx = 1;
    s.maxidx = 0;
    s.err = 0;
    for (int i = 0; i <= NPOS; i++) {
        s.kinds[i] = 0;
        s.vals[i] = 0;
    }
    va_copy(s.ap, ap);
    int has_dollar = 0;
    for (const char *p = fmt; *p; p++)
        if (*p == '$') {
            has_dollar = 1;
            break;
        }
    if (has_dollar) {
        s.mode = 1;
        run(&o, &s, fmt);
        if (s.used_pos && !s.err) {
            for (int i = 1; i <= s.maxidx; i++) {
                int k = s.kinds[i] ? s.kinds[i] - 1 : K_INT;
                s.mode = 0;
                s.vals[i] = getarg(&s, 0, k);
            }
            s.mode = 2;
        } else {
            s.mode = 0;
        }
        s.nextidx = 1;
        s.used_pos = 0;
    }
    if (!s.err) run(&o, &s, fmt);
    va_end(s.ap);
    if (s.err || o.err) {
        LS_ERRNO = s.err ? s.err : o.err;
        return -1;
    }
    out_flush(&o);
    return (int)o.total;
}

/* ---- the snprintf family ---- */
struct bufsink {
    char *s;
    size_t cap;                           /* bytes we may store (without the NUL) */
    size_t pos;                           /* bytes stored */
    size_t slen;                          /* fortify sprintf: the object size */
    int chk;
};

static int buf_put(void *c, const char *p, size_t n) {
    struct bufsink *b = c;
    if (b->chk && n >= b->slen - b->pos) __ls_fatal("buffer overflow detected");
    size_t room = b->cap - b->pos, k = n < room ? n : room;
    for (size_t i = 0; i < k; i++) b->s[b->pos + i] = p[i];
    b->pos += k;
    return 0;
}

static int do_snprintf(char *s, size_t n, const char *fmt, va_list ap) {
    if (n > INT_MAX_) {
        LS_ERRNO = LS_EOVERFLOW;
        return -1;
    }
    struct bufsink b = { s, n ? n - 1 : 0, 0, 0, 0 };
    int r = __ls_vformat(buf_put, &b, fmt, ap);
    if (n) s[b.pos] = 0;
    return r;
}

static int do_sprintf(char *s, const char *fmt, va_list ap, size_t slen) {
    struct bufsink b = { s, (size_t)-1, 0, slen, slen != (size_t)-1 };
    int r = __ls_vformat(buf_put, &b, fmt, ap);
    if (b.chk && b.pos >= slen) __ls_fatal("buffer overflow detected");   /* no room for the NUL */
    s[b.pos] = 0;
    return r;
}

LS_API int LS(vsnprintf)(char *s, size_t n, const char *fmt, va_list ap) { return do_snprintf(s, n, fmt, ap); }

LS_API int LS(snprintf)(char *s, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = do_snprintf(s, n, fmt, ap);
    va_end(ap);
    return r;
}

LS_API int LS(vsprintf)(char *s, const char *fmt, va_list ap) { return do_sprintf(s, fmt, ap, (size_t)-1); }

LS_API int LS(sprintf)(char *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = do_sprintf(s, fmt, ap, (size_t)-1);
    va_end(ap);
    return r;
}

/* Fortify variants: Xcode programs call these with the size the compiler
 * knows for the destination. Overflow ends the process. */
LS_API int LS(__vsnprintf_chk)(char *s, size_t maxlen, int flag, size_t slen, const char *fmt, va_list ap) {
    (void)flag;
    if (maxlen > slen) __ls_fatal("buffer overflow detected");
    return do_snprintf(s, maxlen, fmt, ap);
}

LS_API int LS(__snprintf_chk)(char *s, size_t maxlen, int flag, size_t slen, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = LS(__vsnprintf_chk)(s, maxlen, flag, slen, fmt, ap);
    va_end(ap);
    return r;
}

LS_API int LS(__vsprintf_chk)(char *s, int flag, size_t slen, const char *fmt, va_list ap) {
    (void)flag;
    return do_sprintf(s, fmt, ap, slen);
}

LS_API int LS(__sprintf_chk)(char *s, int flag, size_t slen, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = LS(__vsprintf_chk)(s, flag, slen, fmt, ap);
    va_end(ap);
    return r;
}

/* ---- asprintf: grows a malloc'd buffer ---- */
struct asink {
    char *s;
    size_t len, cap;
    int fail;
};

static int as_put(void *c, const char *p, size_t n) {
    struct asink *a = c;
    if (a->len + n + 1 > a->cap) {
        size_t nc = a->cap ? a->cap : 64;
        while (nc < a->len + n + 1) nc *= 2;
        char *t = LS(realloc)(a->s, nc);
        if (!t) {
            a->fail = 1;
            return -1;
        }
        a->s = t;
        a->cap = nc;
    }
    for (size_t i = 0; i < n; i++) a->s[a->len + i] = p[i];
    a->len += n;
    return 0;
}

LS_API int LS(vasprintf)(char **ret, const char *fmt, va_list ap) {
    struct asink a = { 0, 0, 0, 0 };
    int r = __ls_vformat(as_put, &a, fmt, ap);
    if (r >= 0 && !a.fail) as_put(&a, "", 0);       /* makes sure there is a buffer, also for "" */
    if (r < 0 || a.fail) {
        LS(free)(a.s);
        *ret = 0;
        if (a.fail) LS_ERRNO = LS_ENOMEM;
        return -1;
    }
    a.s[a.len] = 0;
    *ret = a.s;
    return r;
}

LS_API int LS(asprintf)(char **ret, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = LS(vasprintf)(ret, fmt, ap);
    va_end(ap);
    return r;
}
