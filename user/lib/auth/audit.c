/* The audit log. Our own code and our own format
 * (research/system-services/RESEARCH.md 2.5), one record per line:
 *
 *   n=.. boot=.. wall=.. src=.. level=.. msg=.. key=value ... prev=.. h=..
 *
 * Values are escaped, so a space always ends a field and a newline always
 * ends a record. h is SHA-256 over the 32 bytes of prev and the text before
 * " prev="; prev is the h of the record before, or zeros for the first. */
#include "internal.h"

enum { FIELDS_MAX = 32, HEX = 2 * AUTH_SHA256_LEN, TAIL = 6 + HEX + 3 + HEX };   /* " prev=" .. " h=" .. */
static const char *const levels[] = { "info", "notice", "warn", "error" };
static const char *const reserved[] = { "n", "boot", "wall", "src", "level", "msg", "prev", "h" };
static const char first_ever[] = "log-start", first_here[] = "log-continue";
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int is(struct auth_span s, const char *t) { return auth_i_same(s.p, s.n, t, auth_i_strlen(t)); }

static int word_ok(struct auth_span w) {
    if (!w.n || w.n > 32 || w.p[0] < 'a' || w.p[0] > 'z') return 0;
    for (size_t i = 1; i < w.n; i++)
        if (!((w.p[i] >= 'a' && w.p[i] <= 'z') || (w.p[i] >= '0' && w.p[i] <= '9') || w.p[i] == '_')) return 0;
    return 1;
}
static int key_ok(struct auth_span k) {
    for (size_t i = 0; i < COUNT(reserved); i++)
        if (is(k, reserved[i])) return 0;
    return word_ok(k);
}
static struct auth_span span(const char *s) { return (struct auth_span){ s, auth_i_strlen(s) }; }

static void link_hash(const uint8_t prev[AUTH_SHA256_LEN], const char *record, size_t n, uint8_t h[AUTH_SHA256_LEN]) {
    struct auth_sha256 c;
    auth_sha256_init(&c);
    auth_sha256_update(&c, prev, AUTH_SHA256_LEN);
    auth_sha256_update(&c, record, n);
    auth_sha256_final(&c, h);
}

/* ---- writing ---- */
static int put(struct auth_head *h, const struct auth_event *e, const char *msg, char *buf, size_t cap, size_t *len) {
    struct auth_out o = { buf, cap, 0 };
    *len = 0;
    if (h->count == UINT64_MAX || (uint32_t)e->level >= COUNT(levels) || !word_ok(span(e->src)) || !msg[0]) return AUTH_EINVAL;
    if (e->nfields > FIELDS_MAX) return AUTH_EINVAL;
    for (size_t i = 0; i < e->nfields; i++) {
        if (!key_ok(span(e->field[i].key))) return AUTH_EINVAL;
        for (size_t j = 0; j < i; j++)
            if (is(span(e->field[i].key), e->field[j].key)) return AUTH_EINVAL;
    }
    auth_i_puts(&o, "n=");
    auth_i_dec(&o, h->count + 1);
    auth_i_puts(&o, " boot=");
    auth_i_dec(&o, e->boot_ns);
    auth_i_puts(&o, " wall=");
    auth_i_dec(&o, e->wall_ns);
    auth_i_puts(&o, " src=");
    auth_i_puts(&o, e->src);
    auth_i_puts(&o, " level=");
    auth_i_puts(&o, levels[e->level]);
    auth_i_puts(&o, " msg=");
    auth_i_escape(&o, msg, auth_i_strlen(msg));
    for (size_t i = 0; i < e->nfields; i++) {
        auth_i_putc(&o, ' ');
        auth_i_puts(&o, e->field[i].key);
        auth_i_putc(&o, '=');
        auth_i_escape(&o, e->field[i].value, e->field[i].len);
    }
    if (o.n > cap || cap - o.n < TAIL + 1) return AUTH_ESPACE;
    uint8_t hash[AUTH_SHA256_LEN];
    link_hash(h->hash, buf, o.n, hash);
    auth_i_puts(&o, " prev=");
    auth_i_hex(&o, h->hash, sizeof h->hash);
    auth_i_puts(&o, " h=");
    auth_i_hex(&o, hash, sizeof hash);
    auth_i_putc(&o, '\n');
    *len = o.n;
    h->count++;
    memcpy(h->hash, hash, sizeof hash);
    return AUTH_OK;
}

static int is_zero(const struct auth_head *h) {
    uint8_t any = 0;
    for (int i = 0; i < AUTH_SHA256_LEN; i++) any |= h->hash[i];
    return !h->count && !any;
}

int auth_audit_start(struct auth_head *h, const struct auth_event *when, char *buf, size_t cap, size_t *len) {
    *len = 0;
    return is_zero(h) ? put(h, when, first_ever, buf, cap, len) : AUTH_EINVAL;
}
int auth_audit_continue(struct auth_head *h, const struct auth_event *when, char *buf, size_t cap, size_t *len) {
    *len = 0;
    return h->count ? put(h, when, first_here, buf, cap, len) : AUTH_EINVAL;
}
int auth_audit_append(struct auth_head *h, const struct auth_event *e, char *buf, size_t cap, size_t *len) {
    *len = 0;
    if (!h->count || is(span(e->msg), first_ever) || is(span(e->msg), first_here)) return AUTH_EINVAL;
    return put(h, e, e->msg, buf, cap, len);
}

/* ---- reading ---- */
struct record { uint64_t n; struct auth_span msg; uint8_t prev[AUTH_SHA256_LEN], h[AUTH_SHA256_LEN]; };

static int value(struct auth_in *in, const char *key, struct auth_span *v) {
    size_t n;
    if (!auth_i_skip(in, key)) return 0;
    *v = auth_i_until(in, ' ');
    return !auth_i_unescape(v->p, v->n, NULL, 0, &n);
}
static int number(struct auth_in *in, const char *key, uint64_t *x) {
    struct auth_span v;
    return value(in, key, &v) && !auth_i_undec(v.p, v.n, UINT64_MAX, x);
}

/* Exactly what `put` could have written; the hashes aren't checked yet. */
static int read_record(struct auth_span line, struct record *r) {
    struct auth_span v, keys[FIELDS_MAX];
    uint64_t x;
    size_t nkeys = 0, level = 0;
    if (line.n < TAIL) return 0;
    struct auth_in tail = { line.p + line.n - TAIL, line.p + line.n };
    struct auth_in in = { line.p, tail.p };
    if (!auth_i_skip(&tail, " prev=") || auth_i_unhex(tail.p, HEX, r->prev, sizeof r->prev)) return 0;
    tail.p += HEX;
    if (!auth_i_skip(&tail, " h=") || auth_i_unhex(tail.p, HEX, r->h, sizeof r->h)) return 0;

    if (!number(&in, "n=", &r->n) || !number(&in, " boot=", &x) || !number(&in, " wall=", &x)) return 0;
    if (!value(&in, " src=", &v) || !word_ok(v) || !value(&in, " level=", &v)) return 0;
    while (level < COUNT(levels) && !is(v, levels[level])) level++;
    if (level == COUNT(levels) || !value(&in, " msg=", &r->msg) || !r->msg.n) return 0;
    while (in.p < in.end) {
        in.p++;                          /* the space that ended the value */
        struct auth_in field = { in.p, NULL };
        auth_i_until(&in, ' ');
        field.end = in.p;
        struct auth_span k = auth_i_until(&field, '=');
        if (nkeys == FIELDS_MAX || !key_ok(k) || !value(&field, "=", &v)) return 0;
        for (size_t i = 0; i < nkeys; i++)
            if (auth_i_same(k.p, k.n, keys[i].p, keys[i].n)) return 0;
        keys[nkeys++] = k;
    }
    return 1;
}

static int same_hash(const uint8_t *a, const uint8_t *b) { return auth_equal(a, b, AUTH_SHA256_LEN); }

static enum auth_why check_line(struct auth_span line, int whole, int first, const struct auth_head *from,
                                const struct auth_head *stored, struct auth_check *out) {
    struct record r;
    uint8_t h[AUTH_SHA256_LEN];
    if (!whole) return AUTH_WHY_TORN;
    if (!read_record(line, &r)) return AUTH_WHY_FORMAT;
    link_hash(r.prev, line.p, line.n - TAIL, h);
    if (!same_hash(h, r.h)) return AUTH_WHY_HASH;
    int starts = is(r.msg, first_ever), continues = is(r.msg, first_here);
    if (first) {
        /* What must have come before: nothing, or the file before. */
        struct auth_head before = { r.n - 1, { 0 } };
        memcpy(before.hash, r.prev, sizeof before.hash);
        if (!(starts && is_zero(&before)) && !(continues && r.n >= 2)) return AUTH_WHY_FIRST;
        if (from && (from->count != before.count || !same_hash(from->hash, before.hash))) return AUTH_WHY_FIRST;
        if (stored && stored->count == before.count && !same_hash(stored->hash, before.hash)) return AUTH_WHY_HEAD;
        out->first = r.n;
    } else {
        if (starts || continues) return AUTH_WHY_FIRST;
        if (r.n != out->end.count + 1) return AUTH_WHY_NUMBER;
        if (!same_hash(r.prev, out->end.hash)) return AUTH_WHY_PREV;
    }
    if (stored && stored->count == r.n && !same_hash(stored->hash, r.h)) return AUTH_WHY_HEAD;
    out->end.count = r.n;
    memcpy(out->end.hash, r.h, sizeof r.h);
    return AUTH_WHY_NONE;
}

enum auth_verdict auth_audit_verify(const char *text, size_t n, const struct auth_head *from,
                                    const struct auth_head *stored, struct auth_check *out) {
    struct auth_in in = { text, text + n };
    struct auth_span line;
    int whole;
    uint64_t nr = 0;
    memset(out, 0, sizeof *out);
    if (from) out->end = *from;
    while (!out->why && auth_i_line(&in, &line, &whole)) {
        nr++;
        out->why = check_line(line, whole, nr == 1, from, stored, out);
    }
    if (!nr && !(stored && stored->count > out->end.count)) {
        nr = 1;                          /* even an empty log has its first record */
        out->why = AUTH_WHY_FIRST;
    }
    if (out->why) {
        out->line = nr;
        out->verdict = AUTH_LOG_BAD;
    } else if (stored && stored->count > out->end.count) out->verdict = AUTH_LOG_CUT;
    else if (stored && stored->count + 1 < out->first) out->verdict = AUTH_LOG_UNCOVERED;
    else if (stored && stored->count < out->end.count) out->verdict = AUTH_LOG_AHEAD;
    else out->verdict = AUTH_LOG_GOOD;
    return out->verdict;
}

int auth_audit_get(const char *line, size_t n, const char *key, void *buf, size_t cap, size_t *len) {
    struct auth_in in = { line, line + n };
    *len = 0;
    while (in.p < in.end) {
        struct auth_in field = { in.p, NULL };
        auth_i_until(&in, ' ');
        field.end = in.p;
        if (in.p < in.end) in.p++;
        struct auth_span k = auth_i_until(&field, '=');
        if (field.p < field.end && is(k, key)) return auth_i_unescape(field.p + 1, (size_t)(field.end - field.p - 1), buf, cap, len);
    }
    return AUTH_EINVAL;
}
