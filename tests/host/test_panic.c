/* Host tests for the panic payload (kernel/lib/panic_payload.c): the digit
 * packing, the record, fitting the log, the text rendering. Our own code.
 *
 * Oracles: tools/panic-decode.py (Python's zlib) must inflate every URL
 * back to the exact record; tools/qr-oracle (CoreImage) must read the
 * rendered text back to the URL. A fuzz loop runs under ASan/UBSan. */
#include "check.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "deflate.h"
#include "panic_payload.h"

#ifndef QR_ORACLE
#define QR_ORACLE "build/host/qr-oracle"
#endif
#ifndef QR_TMP
#define QR_TMP "build/host/qr-tmp"
#endif
#define DECODER "tools/panic-decode.py"

static uint32_t rng = 4242;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static struct qr_code q;

/* ---- an independent digit decoder ---- */
static long undigits(const char *d, size_t nd, uint8_t *out) {
    if (!nd) return 0;
    size_t groups = (nd + 3) / 4, last = nd - 4 * (groups - 1);
    static const int maxbits[5] = { 0, 3, 6, 9, 13 };
    size_t n = (13 * (groups - 1) + (size_t)maxbits[last]) / 8;
    long r = (long)(8 * n) - (long)(13 * (groups - 1));
    if (r < 1 || r > 13) return -1;
    memset(out, 0, n);
    size_t bit = 0;
    for (size_t g = 0; g < groups; g++) {
        int width = g + 1 < groups ? 13 : (int)r;
        size_t len = g + 1 < groups ? 4 : last;
        uint32_t v = 0;
        for (size_t k = 0; k < len; k++) v = v * 10 + (uint32_t)(d[4 * g + k] - '0');
        if (v >> width) return -1;
        for (int b = width - 1; b >= 0; b--, bit++)
            if ((v >> b) & 1) out[bit / 8] |= (uint8_t)(0x80 >> (bit % 8));
    }
    return (long)n;
}

static void digit_tests(void) {
    static uint8_t in[400], back[400];
    static char d[1000];
    for (size_t n = 0; n < 300; n++) {
        for (size_t i = 0; i < n; i++) in[i] = (uint8_t)rnd();
        if (n % 7 == 0) memset(in, 0xff, n);        /* largest group values */
        size_t nd = panic_digits(in, n, d);
        CHECK(nd == panic_digits_len(n));
        long m = undigits(d, nd, back);
        CHECK(m == (long)n && !memcmp(in, back, n));
        for (size_t i = 0; i < nd; i++) CHECK(d[i] >= '0' && d[i] <= '9');
    }
    /* 13 bits -> 4 digits: 2 bytes = 16 bits = one group + 3 bits (1 digit). */
    CHECK(panic_digits_len(2) == 5);
    CHECK(panic_digits_len(13) == 32);        /* 104 bits = 8 full groups */
    uint8_t ff[2] = { 0xff, 0xff };
    CHECK(panic_digits(ff, 2, d) == 5 && !memcmp(d, "81917", 5));
}

/* ---- the record, read back ---- */
struct parsed {
    const uint8_t *msg; size_t msg_len;
    uint64_t flags, cpu, uptime;
    const uint8_t *build, *thread, *fault, *log;
    size_t build_len, thread_len, fault_len, log_len;
    int ok;
};

static int uleb(const uint8_t *p, size_t n, size_t *i, uint64_t *v) {
    *v = 0;
    for (int s = 0; s < 64; s += 7) {
        if (*i >= n) return -1;
        uint8_t b = p[(*i)++];
        *v |= (uint64_t)(b & 0x7f) << s;
        if (!(b & 0x80)) return 0;
    }
    return -1;
}

static struct parsed parse(const uint8_t *p, size_t n) {
    struct parsed r;
    memset(&r, 0, sizeof r);
    size_t i = 0;
    int last = 0;
    while (i < n) {
        uint8_t tag = p[i++];
        uint64_t len;
        if (uleb(p, n, &i, &len) < 0 || len > n - i) return r;
        const uint8_t *val = p + i;
        if (tag <= last) return r;        /* the builder writes fields in tag order, once */
        last = tag;
        size_t j = 0;
        switch (tag) {
        case PT_MESSAGE: r.msg = val; r.msg_len = len; break;
        case PT_FLAGS: if (uleb(val, len, &j, &r.flags) < 0) return r; break;
        case PT_BUILD: r.build = val; r.build_len = len; break;
        case PT_CPU: if (uleb(val, len, &j, &r.cpu) < 0) return r; break;
        case PT_UPTIME: if (uleb(val, len, &j, &r.uptime) < 0) return r; break;
        case PT_THREAD: r.thread = val; r.thread_len = len; break;
        case PT_FAULT: r.fault = val; r.fault_len = len; break;
        case PT_LOG: r.log = val; r.log_len = len; break;
        default: return r;
        }
        i += len;
    }
    r.ok = r.msg != 0;
    return r;
}

/* ---- cases for the decoder oracle ---- */
#define MAX_URLS 400
static char *urls[MAX_URLS];
static uint8_t *raws[MAX_URLS];
static size_t raw_lens[MAX_URLS];
static int nurls;

static void keep(void) {
    if (nurls == MAX_URLS) return;
    size_t n;
    const uint8_t *r = panic_payload_raw(&n);
    urls[nurls] = strdup(panic_payload_url());
    raws[nurls] = malloc(n + 1);
    memcpy(raws[nurls], r, n);
    raw_lens[nurls++] = n;
}

static char logbuf[PANIC_LOG_MAX + 4096], msgbuf[3000];

static void make_log(size_t n, int density) {
    static const char *const w[] = { "c2o: ", "sched ", "cpu 3 ", "thread 'idle' ", "0xffff000040212345 ",
                                     "pid 12 ", "vfs ", "ok", "fault ", "init " };
    size_t i = 0;
    while (i < n) {
        if ((int)(rnd() % 100) < density) { logbuf[i++] = '\n'; continue; }
        const char *s = w[rnd() % 10];
        for (size_t k = 0; s[k] && i < n; k++) logbuf[i++] = s[k];
    }
}

/* Check one build against the report it came from. */
static void check_build(const struct panic_report *r, int maxv, const struct panic_qr_info *in) {
    const char *u = panic_payload_url();
    size_t pl = strlen(PANIC_URL_PREFIX);
    CHECK(!strncmp(u, PANIC_URL_PREFIX, pl));
    CHECK(strlen(u) == in->url_len);
    for (const char *c = u + pl; *c; c++)
        if (*c < '0' || *c > '9') { CHECK(!"non-digit in the URL"); break; }
    CHECK(q.version >= 1 && q.version == in->version);
    size_t n;
    const uint8_t *raw = panic_payload_raw(&n);
    CHECK(n == in->raw_len);
    static uint8_t z[4000];
    long zl = undigits(u + pl, strlen(u + pl), z);
    CHECK(zl == (long)in->zlib_len);
    struct parsed p = parse(raw, n);
    CHECK(p.ok);
    if (!p.ok) return;
    /* The message: whole, or cut with the flag. */
    size_t want = r->msg_len;
    if (!(p.flags & PF_MSG_CUT)) CHECK(!r->msg_cut && p.msg_len == want && (!want || !memcmp(p.msg, r->msg, want)));
    else if (r->msg_cut && want <= PANIC_MSG_MAX) CHECK(p.msg_len == want && !memcmp(p.msg, r->msg, want));
    else CHECK(p.msg_len < want && p.msg_len <= PANIC_MSG_MAX && !memcmp(p.msg, r->msg, p.msg_len));
    CHECK(p.cpu == r->cpu && p.uptime == r->uptime_ms);
    if (r->build) CHECK(p.build_len == strlen(r->build) && !memcmp(p.build, r->build, p.build_len));
    if (r->thread) CHECK(p.thread_len == strlen(r->thread) && !memcmp(p.thread, r->thread, p.thread_len));
    if (r->has_fault) {
        CHECK(p.fault_len == 1 + 8 * PANIC_FRAME_WORDS && p.fault[0] == r->vector);
        for (int i = 0; p.fault && i < PANIC_FRAME_WORDS; i++) {
            uint64_t v = 0;
            for (int b = 0; b < 8; b++) v |= (uint64_t)p.fault[1 + 8 * i + b] << (8 * b);
            CHECK(v == r->frame[i]);
        }
    } else {
        CHECK(!p.fault);
    }
    /* The log: a suffix of the input that starts a line, newest kept. */
    size_t ll = r->log_len > PANIC_LOG_MAX ? PANIC_LOG_MAX : r->log_len;
    const char *lg = r->log + (r->log_len - ll);
    int whole = r->log_whole && r->log_len <= PANIC_LOG_MAX;
    CHECK(p.log_len == in->log_bytes);
    if (p.log) {
        CHECK(p.log_len <= ll && !memcmp(p.log, lg + ll - p.log_len, p.log_len));
        size_t from = ll - p.log_len;
        CHECK((from == 0 && whole) || (from > 0 && lg[from - 1] == '\n'));
    }
    int cut = ll && (p.log_len < ll || !whole);
    CHECK(!!(p.flags & PF_LOG_CUT) == cut);
    /* Version: max_version unless the fields without the log need more
     * (rebuilt last: it replaces the URL and record). */
    if (q.version > maxv) {
        struct panic_report bare = *r;      /* no log text, the same flags */
        bare.log = "\n";
        bare.log_len = 1;
        bare.log_whole = 0;
        struct panic_qr_info i2;
        CHECK(panic_payload_build(&bare, maxv, &q, &i2) == 0);
        CHECK(q.version > maxv);
    }
}

/* The log carried is maximal: offered one more line (same flags, same
 * version), the builder still can't fit it. Rebuilds: call last. */
static int maximal_checked;
static void check_maximal(const struct panic_report *r, int maxv, const struct panic_qr_info *in) {
    size_t ll = r->log_len > PANIC_LOG_MAX ? PANIC_LOG_MAX : r->log_len;
    const char *lg = r->log + (r->log_len - ll);
    size_t carried = in->log_bytes;
    if (!r->log || carried >= ll || in->version != maxv) return;
    size_t from = ll - carried;                 /* lg[from - 1] ends the line before */
    if (from < 2) return;
    size_t ps = from - 1;
    while (ps > 0 && lg[ps - 1] != '\n') ps--;
    if (ps == 0) return;                        /* the line before may be partial or first */
    struct panic_report r2 = *r;
    r2.log = lg + ps - 1;                       /* starts with that '\n': not whole */
    r2.log_len = ll - ps + 1;
    r2.log_whole = 0;
    struct panic_qr_info i2;
    CHECK(panic_payload_build(&r2, maxv, &q, &i2) == 0);
    CHECK(i2.log_bytes == carried);
    if (i2.log_bytes != carried)
        fprintf(stderr, "  not maximal: carried %zu, then %zu of %zu\n", carried, i2.log_bytes, r2.log_len);
    maximal_checked++;
}

static void payload_tests(void) {
    static struct panic_report r;
    struct panic_qr_info info;
    /* A typical kernel fault: frame, thread, 10 KiB of log. */
    memset(&r, 0, sizeof r);
    r.msg = "unhandled exception";
    r.msg_len = strlen(r.msg);
    r.build = "fc4d1b8c0ffe-dirty";
    r.thread = "init";
    r.cpu = 2;
    r.uptime_ms = 123456;
    r.has_fault = 1;
    r.vector = 4;
    for (int i = 0; i < PANIC_FRAME_WORDS; i++) r.frame[i] = i < 31 ? 0xffff000040200000ull + (uint64_t)i * 8 : 0;
    r.frame[33] = 0x96000006;            /* esr */
    r.frame[32] = 0x3c5;                 /* spsr */
    make_log(10000, 4);
    r.log = logbuf;
    r.log_len = 10000;
    for (int maxv = 6; maxv <= 40; maxv += 2) {
        CHECK(panic_payload_build(&r, maxv, &q, &info) == 0);
        keep();
        check_build(&r, maxv, &info);
        if (maxv == 12 || maxv == 20 || maxv == 40)
            printf("test_panic: typical fault at max v%d: v%d, %zu log lines (%zu bytes), record %zu -> zlib %zu, "
                   "URL %zu chars\n", maxv, info.version, (size_t)info.log_lines, info.log_bytes, info.raw_len,
                   info.zlib_len, info.url_len);
    }
    /* Maximal: one more line would not fit (same version). */
    CHECK(panic_payload_build(&r, 14, &q, &info) == 0);
    size_t carried = info.log_bytes;
    if (carried < r.log_len) {
        size_t from = r.log_len - carried - 1;      /* the newline ending the previous line */
        while (from > 0 && logbuf[from - 1] != '\n') from--;
        /* Start at the newline before that line, not whole: the same
         * flags, one more line on offer. */
        CHECK(from > 0);
        struct panic_report r2 = r;
        r2.log = logbuf + from - 1;
        r2.log_len = r.log_len - from + 1;
        r2.log_whole = 0;
        CHECK(panic_payload_build(&r2, 14, &q, &info) == 0);
        CHECK(info.log_bytes == carried);           /* the extra line didn't fit */
    }

    /* Edge cases. */
    struct panic_report e;
    memset(&e, 0, sizeof e);
    CHECK(panic_payload_build(&e, 1, &q, &info) == 0);          /* nothing at all */
    keep();
    CHECK(panic_payload_build(&e, 0, &q, &info) == -1);
    CHECK(panic_payload_build(&e, 41, &q, &info) == -1);
    CHECK(panic_payload_build(0, 10, &q, &info) == -1);
    CHECK(panic_payload_build(&e, 10, 0, &info) == -1);
    e.msg = "x";
    e.msg_len = 1;
    e.log = "no newline at all";
    e.log_len = strlen(e.log);
    e.log_whole = 0;                    /* starts mid-line: nothing usable */
    CHECK(panic_payload_build(&e, 10, &q, &info) == 0);
    check_build(&e, 10, &info);
    CHECK(info.log_bytes == 0 && (info.flags & PF_LOG_CUT));
    e.log_whole = 1;                    /* the very first line: usable */
    CHECK(panic_payload_build(&e, 10, &q, &info) == 0);
    keep();
    check_build(&e, 10, &info);
    CHECK(info.log_bytes == e.log_len && !(info.flags & PF_LOG_CUT));
    /* A huge message: cut to PANIC_MSG_MAX, flagged; random bytes so it
     * doesn't compress: needs more than a small version. */
    for (size_t i = 0; i < sizeof msgbuf; i++) msgbuf[i] = (char)rnd();
    e.msg = msgbuf;
    e.msg_len = sizeof msgbuf;
    CHECK(panic_payload_build(&e, 5, &q, &info) == 0);
    keep();
    CHECK(info.flags & PF_MSG_CUT);
    CHECK(q.version > 5);
    check_build(&e, 5, &info);
    /* A message the caller already cut (panic()'s buffer): flag 2. */
    e.msg = "cut by the caller";
    e.msg_len = 17;
    e.msg_cut = 1;
    CHECK(panic_payload_build(&e, 5, &q, &info) == 0);
    keep();
    CHECK(info.flags & PF_MSG_CUT);
    check_build(&e, 5, &info);
    e.msg_cut = 0;
    /* A log pointer with nothing in it: no log, not "cut". */
    e.log = "x";
    e.log_len = 0;
    e.log_whole = 0;
    CHECK(panic_payload_build(&e, 5, &q, &info) == 0);
    CHECK(info.log_bytes == 0 && !(info.flags & PF_LOG_CUT));
    check_build(&e, 5, &info);
    /* A log longer than PANIC_LOG_MAX. */
    make_log(sizeof logbuf, 3);
    e.msg = "big log";
    e.msg_len = 7;
    e.log = logbuf;
    e.log_len = sizeof logbuf;
    e.log_whole = 1;
    CHECK(panic_payload_build(&e, 40, &q, &info) == 0);
    keep();
    check_build(&e, 40, &info);
    CHECK(info.flags & PF_LOG_CUT);

    /* Fuzz (ASan/UBSan watch every buffer). */
    for (int t = 0; t < 250; t++) {
        memset(&r, 0, sizeof r);
        size_t ml = rnd() % 5 == 0 ? rnd() % sizeof msgbuf : rnd() % 80;
        for (size_t i = 0; i < ml; i++) msgbuf[i] = (char)(rnd() % 3 ? 0x20 + rnd() % 95 : rnd());
        r.msg = ml || rnd() % 2 ? msgbuf : 0;
        r.msg_len = ml;
        r.build = rnd() % 4 ? "0123456789ab" : 0;
        r.thread = rnd() % 3 ? "worker" : 0;
        r.cpu = rnd() % 8;
        r.uptime_ms = (uint64_t)rnd() << (rnd() % 30);
        r.has_fault = rnd() % 2;
        r.vector = (uint8_t)(rnd() % 16);
        for (int i = 0; i < PANIC_FRAME_WORDS; i++) r.frame[i] = (uint64_t)rnd() << 32 | rnd();
        size_t ll = rnd() % 3 ? rnd() % 6000 : rnd() % sizeof logbuf;
        make_log(ll, (int)(rnd() % 30));
        if (rnd() % 5 == 0)
            for (size_t i = 0; i < ll; i++) logbuf[i] = (char)rnd();
        r.log = ll || rnd() % 2 ? logbuf : 0;
        r.log_len = ll;
        r.log_whole = (int)(rnd() % 2);
        int maxv = 1 + (int)(rnd() % 40);
        int got = panic_payload_build(&r, maxv, &q, &info);
        CHECK(got == 0);
        if (got) continue;
        if (t % 2 == 0) keep();
        check_build(&r, maxv, &info);
        if (got == 0) check_maximal(&r, maxv, &info);
    }
}

static void run_decoder(void) {
    char path[256], out[256], cmd[1024];
    mkdir(QR_TMP, 0755);
    snprintf(path, sizeof path, "%s/urls.txt", QR_TMP);
    snprintf(out, sizeof out, "%s/urls.out", QR_TMP);
    FILE *f = fopen(path, "w");
    if (!f) { CHECK(!"can't write"); return; }
    for (int i = 0; i < nurls; i++) fprintf(f, "%s\n", urls[i]);
    fclose(f);
    snprintf(cmd, sizeof cmd, "python3 -I %s --batch %s > %s", DECODER, path, out);
    CHECK(system(cmd) == 0);
    FILE *o = fopen(out, "r");
    if (!o) { CHECK(!"no decoder output"); return; }
    static char line[2 * DEFLATE_MAX_IN + 64];
    int good = 0;
    for (int i = 0; i < nurls; i++) {
        if (!fgets(line, sizeof line, o)) { CHECK(!"decoder output short"); break; }
        line[strcspn(line, "\n")] = 0;
        int ok = !strncmp(line, "ok ", 3) && strlen(line + 3) == 2 * raw_lens[i];
        for (size_t k = 0; ok && k < raw_lens[i]; k++) {
            unsigned b;
            sscanf(line + 3 + 2 * k, "%2x", &b);
            ok = b == raws[i][k];
        }
        CHECK(ok);
        if (!ok) fprintf(stderr, "  url %d: %.80s\n", i, line);
        good += ok;
    }
    fclose(o);
    printf("test_panic: the reference decoder read %d of %d URLs back to their records\n", good, nurls);
}

/* ---- rendering ---- */
static char text[200000];
static size_t tlen;
static void tout(char c) { if (tlen < sizeof text) text[tlen++] = c; }

static void render_tests(void) {
    static struct panic_report r;
    struct panic_qr_info info;
    memset(&r, 0, sizeof r);
    r.msg = "render test";
    r.msg_len = 11;
    make_log(3000, 5);
    r.log = logbuf;
    r.log_len = 3000;
    r.log_whole = 1;
    char *expect = 0;
    char path[256];
    snprintf(path, sizeof path, "%s/serial.txt", QR_TMP);
    FILE *f = fopen(path, "w");
    int symbols = 0;
    for (int colour = 0; colour < 2; colour++)
        for (int maxv = 3; maxv <= 30; maxv += 9) {
            CHECK(panic_payload_build(&r, maxv, &q, &info) == 0);
            tlen = 0;
            panic_qr_render(&q, colour, tout);
            /* Parse it back: rows of half blocks, the quiet zone light. */
            int rows = 0, bad = 0, total = q.size + 8;   /* the standard's 4-module quiet zone */
            size_t i = 0;
            while (i < tlen) {
                if (colour) {
                    CHECK(!strncmp(text + i, "\x1b[30;107m", 9));
                    i += 9;
                }
                int x = 0;
                while (i < tlen && text[i] != '\n' && text[i] != '\x1b') {
                    int top, bot;
                    if (text[i] == ' ') { top = bot = 0; i++; }
                    else {
                        unsigned char c3 = (unsigned char)text[i + 2];
                        top = c3 == 0x88 || c3 == 0x80;
                        bot = c3 == 0x88 || c3 == 0x84;
                        i += 3;
                    }
                    if (!colour) { top = !top; bot = !bot; }
                    int y = 2 * rows;
                    bad += top != qr_module(&q, x - 4, y - 4);
                    bad += bot != qr_module(&q, x - 4, y + 1 - 4);
                    x++;
                }
                if (colour) { CHECK(!strncmp(text + i, "\x1b[0m", 4)); i += 4; }
                CHECK(text[i] == '\n');
                i++;
                CHECK(x == total);
                rows++;
            }
            CHECK(bad == 0);
            CHECK(rows == (q.size + 9) / 2);     /* 4 above, 5 below: even */
            if (f) {
                fprintf(f, "noise before\nc2o: panic qr: test\n");
                for (size_t k = 0; k < tlen; k++)
                    fputs(text[k] == '\n' ? "\r\n" : (char[2]){ text[k], 0 }, f);
                fprintf(f, "c2o: panic qr end\n");
            }
            free(expect);
            expect = strdup(panic_payload_url());
            symbols++;
        }
    if (f) fclose(f);
    free(expect);
    if (access(QR_ORACLE, X_OK) != 0) {
        printf("test_panic: %s missing: rendered text not decoded (macOS only)\n", QR_ORACLE);
        return;
    }
    char cmd[512];
    snprintf(cmd, sizeof cmd, "%s serial %s", QR_ORACLE, path);
    FILE *p = popen(cmd, "r");
    static char line[20000];
    int good = 0;
    while (p && fgets(line, sizeof line, p)) {
        line[strcspn(line, "\n")] = 0;
        char *t = strstr(line, " text=");
        int ok = !strncmp(line, "ok ", 3) && t && !strncmp(t + 6, PANIC_URL_PREFIX, strlen(PANIC_URL_PREFIX));
        CHECK(ok);
        good += ok;
    }
    if (p) CHECK(pclose(p) == 0);
    CHECK(good == symbols);
    printf("test_panic: CoreImage read %d of %d rendered symbols (colour and plain)\n", good, symbols);
}

int main(void) {
    digit_tests();
    payload_tests();
    printf("test_panic: maximal log checked on %d fuzzed reports\n", maximal_checked);
    render_tests();
    run_decoder();
    for (int i = 0; i < nurls; i++) { free(urls[i]); free(raws[i]); }
    CHECK_DONE("test_panic");
}
