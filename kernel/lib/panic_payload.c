/* Panic report payload (format 1) and its QR code. Our own code; the
 * format is ours and is written down in docs/modules/panic.md.
 *
 * Why these choices (decision 009, research/panic-qr/RESEARCH.md):
 *  - zlib, because every browser inflates it natively
 *    (DecompressionStream("deflate")), so the decoder page needs no library;
 *  - numeric mode for the data: 13 bits -> 4 digits costs 13.33 bits in the
 *    QR (3 digits per 10 bits), 97.5% efficient, digits are URL-safe and
 *    unchanged by every scanner; base64url in byte mode is 75%, Base45 in
 *    alphanumeric mode 97% but needs '%' and ' ' in the URL;
 *  - the URL prefix in byte mode (lower case and '#' aren't alphanumeric).
 *
 * Panic-safe: no heap, no locks, static buffers, one caller at a time. */
#include "panic_payload.h"
#include "deflate.h"
#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

#define ZLIB_MAX 3000                         /* > version 40-L's numeric capacity in bytes */

static uint8_t raw[DEFLATE_MAX_IN];
static size_t raw_len;
static uint8_t zbuf[ZLIB_MAX];
static size_t zlib_len;
static char url[sizeof PANIC_URL_PREFIX + ZLIB_MAX * 8 / 13 * 4 + 16];
static size_t url_len;

_Static_assert(PANIC_MSG_MAX + PANIC_LOG_MAX + 1024 <= DEFLATE_MAX_IN, "the record must fit the compressor");

const char *panic_payload_url(void) { return url; }
const uint8_t *panic_payload_raw(size_t *len) { *len = raw_len; return raw; }

/* ---- digits ---- */
static int digits_for_bits(int r) { return r <= 3 ? 1 : r <= 6 ? 2 : r <= 9 ? 3 : 4; }

size_t panic_digits_len(size_t n) {
    size_t bits = n * 8, full = bits / 13;
    int r = (int)(bits % 13);
    return full * 4 + (r ? (size_t)digits_for_bits(r) : 0);
}

size_t panic_digits(const uint8_t *in, size_t n, char *out) {
    size_t bits = n * 8, o = 0;
    for (size_t pos = 0; pos < bits;) {
        int take = bits - pos >= 13 ? 13 : (int)(bits - pos);
        uint32_t v = 0;
        for (int k = 0; k < take; k++, pos++) v = v << 1 | ((in[pos >> 3] >> (7 - (pos & 7))) & 1);
        int nd = take == 13 ? 4 : digits_for_bits(take);
        for (int d = nd - 1; d >= 0; d--) { out[o + (size_t)d] = (char)('0' + v % 10); v /= 10; }
        o += (size_t)nd;
    }
    return o;
}

/* ---- the record ---- */
static int put_uleb(uint8_t *p, size_t *at, size_t cap, uint64_t v) {
    do {
        if (*at >= cap) return -1;
        uint8_t b = v & 0x7f;
        v >>= 7;
        p[(*at)++] = (uint8_t)(b | (v ? 0x80 : 0));
    } while (v);
    return 0;
}

static int put_field(uint8_t tag, const void *val, size_t len) {
    if (raw_len >= sizeof raw) return -1;
    raw[raw_len++] = tag;
    if (put_uleb(raw, &raw_len, sizeof raw, len) < 0 || len > sizeof raw - raw_len) return -1;
    if (len) memcpy(raw + raw_len, val, len);
    raw_len += len;
    return 0;
}

static int put_uint_field(uint8_t tag, uint64_t v) {
    uint8_t tmp[10];
    size_t n = 0;
    put_uleb(tmp, &n, sizeof tmp, v);
    return put_field(tag, tmp, n);
}

static size_t text_len(const char *s, size_t max) {
    size_t n = 0;
    while (s && n < max && s[n]) n++;
    return n;
}

static int build_record(const struct panic_report *r, size_t msg_len, size_t log_from, unsigned flags) {
    raw_len = 0;
    if (put_field(PT_MESSAGE, r->msg, msg_len) < 0) return -1;
    if (flags && put_uint_field(PT_FLAGS, flags) < 0) return -1;
    if (r->build && put_field(PT_BUILD, r->build, text_len(r->build, 64)) < 0) return -1;
    if (put_uint_field(PT_CPU, r->cpu) < 0 || put_uint_field(PT_UPTIME, r->uptime_ms) < 0) return -1;
    if (r->thread && put_field(PT_THREAD, r->thread, text_len(r->thread, 64)) < 0) return -1;
    if (r->has_fault) {
        uint8_t f[1 + 8 * PANIC_FRAME_WORDS];
        f[0] = r->vector;
        for (int i = 0; i < PANIC_FRAME_WORDS; i++)
            for (int b = 0; b < 8; b++) f[1 + 8 * i + b] = (uint8_t)(r->frame[i] >> (8 * b));
        if (put_field(PT_FAULT, f, sizeof f) < 0) return -1;
    }
    if (log_from < r->log_len && put_field(PT_LOG, r->log + log_from, r->log_len - log_from) < 0) return -1;
    return 0;
}

/* ---- fitting ---- */
static struct qr_segment segs[2];
static char digits[sizeof url];

/* Build, compress and digit-encode; 1 if it fits version v at ECC L. */
static int try_fit(const struct panic_report *r, size_t msg_len, size_t log_from, unsigned flags, int v) {
    if (build_record(r, msg_len, log_from, flags) < 0) return 0;
    long z = zlib_compress(raw, raw_len, zbuf, sizeof zbuf);
    if (z < 0) return 0;
    zlib_len = (size_t)z;
    size_t nd = panic_digits(zbuf, (size_t)z, digits);
    segs[0] = (struct qr_segment){ QR_MODE_BYTE, PANIC_URL_PREFIX, sizeof PANIC_URL_PREFIX - 1 };
    segs[1] = (struct qr_segment){ QR_MODE_NUMERIC, digits, nd };
    long need = qr_segments_bits(segs, 2, v);
    return need >= 0 && need <= qr_data_bits(v, QR_ECC_L);
}

/* The first line start at or after `at` (r->log_len if none). A log that
 * doesn't start at the first byte ever logged begins mid-line: skip that. */
static size_t line_start(const struct panic_report *r, size_t at) {
    if (at == 0 && r->log_whole) return 0;
    if (at == 0) at = 1;
    while (at < r->log_len && r->log[at - 1] != '\n') at++;
    return at;
}

/* The flags for a record whose log starts at `from`. */
static unsigned flags_for(const struct panic_report *r, unsigned flags, size_t from) {
    return flags | ((r->log_len && (from > 0 || !r->log_whole)) ? PF_LOG_CUT : 0);
}

int panic_payload_build(const struct panic_report *r, int max_version, struct qr_code *q,
                        struct panic_qr_info *info) {
    url[0] = 0;
    url_len = 0;
    if (!r || !q || max_version < QR_MIN_VERSION || max_version > QR_MAX_VERSION) return -1;
    struct panic_report rr = *r;
    if (!rr.msg) rr.msg_len = 0;
    if (!rr.log) rr.log_len = 0;
    if (rr.log_len > PANIC_LOG_MAX) {           /* keep the newest */
        rr.log += rr.log_len - PANIC_LOG_MAX;
        rr.log_len = PANIC_LOG_MAX;
        rr.log_whole = 0;
    }
    unsigned flags = rr.msg_cut ? PF_MSG_CUT : 0;
    size_t msg_len = rr.msg_len;
    if (msg_len > PANIC_MSG_MAX) { msg_len = PANIC_MSG_MAX; flags |= PF_MSG_CUT; }

    /* Everything but the log must fit: in max_version if it can, else the
     * smallest larger version, else (version 40) with the message cut. */
    size_t none = rr.log_len;
    int v = max_version;
    while (v < QR_MAX_VERSION && !try_fit(&rr, msg_len, none, flags_for(&rr, flags, none), v)) v++;
    while (!try_fit(&rr, msg_len, none, flags_for(&rr, flags, none), v)) {
        if (msg_len == 0) return -1;
        msg_len /= 2;
        flags |= PF_MSG_CUT;
    }

    /* The most log that fits: the smallest cut point whose record (from the
     * next line start on) still fits. A longer log makes a longer record,
     * so a binary search finds it. A cut with no line start after it means
     * no log, which fits. */
    size_t lo = 0, hi = rr.log_len;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2, from = line_start(&rr, mid);
        if (from == rr.log_len || try_fit(&rr, msg_len, from, flags_for(&rr, flags, from), v)) hi = mid;
        else lo = mid + 1;
    }
    size_t best = lo < rr.log_len ? line_start(&rr, lo) : rr.log_len;
    flags = flags_for(&rr, flags, best);
    if (!try_fit(&rr, msg_len, best, flags, v)) return -1;   /* rebuild the winner */

    memcpy(url, PANIC_URL_PREFIX, sizeof PANIC_URL_PREFIX - 1);
    memcpy(url + sizeof PANIC_URL_PREFIX - 1, digits, segs[1].len);
    url_len = sizeof PANIC_URL_PREFIX - 1 + segs[1].len;
    url[url_len] = 0;

    if (qr_encode(q, segs, 2, QR_ECC_L, 1, v, -1) < 0) return -1;
    if (info) {
        info->version = q->version;
        info->url_len = url_len;
        info->raw_len = raw_len;
        info->zlib_len = zlib_len;
        info->log_bytes = rr.log_len - best;
        info->log_lines = 0;
        for (size_t i = best; i < rr.log_len; i++) info->log_lines += rr.log[i] == '\n';
        if (best < rr.log_len && rr.log[rr.log_len - 1] != '\n') info->log_lines++;
        info->flags = flags;
    }
    return 0;
}

/* ---- text rendering ---- */
static void put_str(void (*out)(char), const char *s) {
    while (*s) out(*s++);
}

void panic_qr_render(const struct qr_code *q, int colour, void (*out)(char)) {
    int quiet = PANIC_QR_QUIET, span = q->size + 2 * quiet, rows = q->size + 2 * quiet + 1;
    for (int y = 0; y < rows; y += 2) {
        if (colour) put_str(out, "\x1b[30;107m");
        for (int x = 0; x < span; x++) {
            int top = qr_module(q, x - quiet, y - quiet), bot = qr_module(q, x - quiet, y + 1 - quiet);
            if (!colour) { top = !top; bot = !bot; }
            put_str(out, top && bot ? "\xe2\x96\x88" : top ? "\xe2\x96\x80" : bot ? "\xe2\x96\x84" : " ");
        }
        if (colour) put_str(out, "\x1b[0m");
        out('\n');
    }
}
