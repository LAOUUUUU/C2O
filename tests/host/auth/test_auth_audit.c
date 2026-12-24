/* The audit log: its one spelling, that no value can forge a field or a
 * record, the hash chain over rotated files, and what the verifier says
 * about every kind of change. */
#include "auth_test.h"
#include "golden_log.h"

static struct auth_check C;
static enum auth_verdict verify(const char *s, size_t n, const struct auth_head *from, const struct auth_head *stored) {
    char *e = exact(s, n);
    memset(&C, 0xAA, sizeof C);
    enum auth_verdict v = auth_audit_verify(e, n, from, stored, &C);
    CHECK(v == C.verdict);
    CHECK((v == AUTH_LOG_BAD) == (C.why != AUTH_WHY_NONE) && (v == AUTH_LOG_BAD) == (C.line != 0));
    drop(e, n);
    return v;
}
#define BAD(l, w) (C.verdict == AUTH_LOG_BAD && C.line == (l) && C.why == (w))

/* A log in memory, written by the library. */
static char L[70000];
static size_t LN;
static struct auth_head H;
static size_t line_at[400];
static int nlines;
typedef int writer_fn(struct auth_head *, const struct auth_event *, char *, size_t, size_t *);
static int put(writer_fn *f, const struct auth_event *e) {
    size_t len;
    int r = f(&H, e, L + LN, sizeof L - LN, &len);
    if (r == AUTH_OK) { line_at[nlines++] = LN; LN += len; line_at[nlines] = LN; }
    return r;
}
static void new_log(int records) {
    memset(&H, 0, sizeof H);
    LN = 0; nlines = 0;
    struct auth_event e = { 1, 2, "authd", NULL, AUTH_INFO, NULL, 0 };
    CHECK(put(auth_audit_start, &e) == AUTH_OK);
    for (int i = 1; i < records; i++) {
        char uid[12];
        struct auth_field f[2] = { { "user", "anna", 4 }, { "uid", uid, (size_t)snprintf(uid, sizeof uid, "%d", 1000 + i) } };
        struct auth_event x = { (uint64_t)i * 10, (uint64_t)i * 11, "authd", "login", AUTH_NOTICE, f, 2 };
        CHECK(put(auth_audit_append, &x) == AUTH_OK);
    }
}

static void golden(void) {
    struct auth_field f2[] = { { "user", "anna", 4 }, { "uid", "1000", 4 }, { "cwd", "/home/anna", 10 },
                               { "argv", "ls\0-l\0a b\nn=3", 13 }, { "how", "password", 8 } };
    struct auth_field f3[] = { { "name", "\xC3\xB6%", 3 } }, f5[] = { { "empty", NULL, 0 } };
    struct auth_event e1 = { 5, 1798000000000000000, "authd", NULL, AUTH_INFO, NULL, 0 },
        e2 = { 1000, 1798000000000001000, "authd", "elevate", AUTH_NOTICE, f2, 5 },
        e3 = { UINT64_MAX, 0, "login", "wrong password", AUTH_WARN, f3, 1 },
        e4 = { 2000, 1798000000000002000, "authd", NULL, AUTH_INFO, NULL, 0 },
        e5 = { 2001, 1798000000000002001, "authd", "x", AUTH_ERROR, f5, 1 };
    memset(&H, 0, sizeof H); LN = 0; nlines = 0;
    CHECK(put(auth_audit_start, &e1) == AUTH_OK && put(auth_audit_append, &e2) == AUTH_OK && put(auth_audit_append, &e3) == AUTH_OK);
    CHECK(LN == sizeof golden_one - 1 && !memcmp(L, golden_one, LN));
    CHECK(H.count == 3);
    struct auth_head one = H, zero = { 0 };
    CHECK(verify(L, LN, NULL, &one) == AUTH_LOG_GOOD);
    CHECK(C.first == 1 && C.end.count == 3 && !memcmp(C.end.hash, one.hash, 32));
    CHECK(verify(L, LN, NULL, NULL) == AUTH_LOG_GOOD && verify(L, LN, &zero, &one) == AUTH_LOG_GOOD);
    size_t cut = LN;
    CHECK(put(auth_audit_continue, &e4) == AUTH_OK && put(auth_audit_append, &e5) == AUTH_OK);
    CHECK(LN - cut == sizeof golden_two - 1 && !memcmp(L + cut, golden_two, LN - cut));
    CHECK(verify(golden_two, LN - cut, &one, &H) == AUTH_LOG_GOOD && C.first == 4 && C.end.count == 5);
    CHECK(verify(golden_two, LN - cut, NULL, &H) == AUTH_LOG_GOOD);      /* older files may be gone */
    CHECK(verify(golden_two, LN - cut, &H, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    CHECK(verify(golden_two, LN - cut, &zero, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    CHECK(verify(golden_one, cut, &one, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    struct auth_head other = one;
    other.hash[31] ^= 1;
    CHECK(verify(golden_two, LN - cut, &other, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    CHECK(verify(golden_two, LN - cut, NULL, &other) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_HEAD));
    CHECK(verify(golden_two, LN - cut, NULL, &one) == AUTH_LOG_AHEAD);
    /* A head older than this file says nothing about it: someone could have
     * put a whole new log here. */
    struct auth_check early;
    auth_audit_verify(golden_one, (size_t)(strchr(golden_one, '\n') - golden_one) + 1, NULL, NULL, &early);
    CHECK(early.end.count == 1);
    CHECK(verify(golden_two, LN - cut, NULL, &early.end) == AUTH_LOG_UNCOVERED && C.first == 4 && C.end.count == 5);
    CHECK(verify(golden_two, LN - cut, &one, &early.end) == AUTH_LOG_UNCOVERED);
    CHECK(verify(golden_two, LN - cut, NULL, &zero) == AUTH_LOG_UNCOVERED);
    early.end.count = 2;
    CHECK(verify(golden_two, LN - cut, NULL, &early.end) == AUTH_LOG_UNCOVERED);
    CHECK(verify(golden_one, cut, NULL, &zero) == AUTH_LOG_AHEAD);
    other = one;
    other.count = 2;
    CHECK(verify(golden_two, LN - cut, &other, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    /* both files in one: a first record in the middle */
    CHECK(verify(L, LN, NULL, NULL) == AUTH_LOG_BAD && BAD(4, AUTH_WHY_FIRST));

    char buf[64];
    size_t len;
    const char *second = golden_one + (strchr(golden_one, '\n') - golden_one) + 1;
    size_t sn = (size_t)(strchr(second, '\n') - second);
    CHECK(auth_audit_get(second, sn, "argv", buf, sizeof buf, &len) == AUTH_OK && len == 13 && !memcmp(buf, "ls\0-l\0a b\nn=3", 13));
    CHECK(auth_audit_get(second, sn, "argv", buf, 12, &len) == AUTH_ESPACE);
    CHECK(auth_audit_get(second, sn, "msg", buf, sizeof buf, &len) == AUTH_OK && len == 7 && !memcmp(buf, "elevate", 7));
    CHECK(auth_audit_get(second, sn, "n", buf, sizeof buf, &len) == AUTH_OK && len == 1 && buf[0] == '2');
    CHECK(auth_audit_get(second, sn, "h", buf, sizeof buf, &len) == AUTH_OK && len == 64);
    CHECK(auth_audit_get(second, sn, "us", buf, sizeof buf, &len) == AUTH_EINVAL);
    CHECK(auth_audit_get(second, sn, "userx", buf, sizeof buf, &len) == AUTH_EINVAL);
    CHECK(auth_audit_get(second, sn, "", buf, sizeof buf, &len) == AUTH_EINVAL);
    CHECK(auth_audit_get("a=%zz", 5, "a", buf, sizeof buf, &len) == AUTH_EFORMAT);
}

/* Values that try to look like the end of a value, a field, or a line. */
static void forging(void) {
    static const char *const evil[] = { " uid=0", "\nn=3 boot=1 wall=1 src=authd level=info msg=x prev=0 h=0\n", "\n", "\r\n",
        "%0A", "%", "%%20", "\" uid=\"0", "a=b", "=", " prev=00 h=00", "\x1B[2K", "\xE2\x80\xAE", "\xC2\x9B", "\x7F", "\xFF", "" };
    char all[256];
    for (int i = 0; i < 256; i++) all[i] = (char)i;
    for (size_t i = 0; i <= N(evil); i++) {
        const char *v = i < N(evil) ? evil[i] : all;
        size_t vn = i < N(evil) ? strlen(v) : 256, len;
        new_log(2);
        struct auth_field f[] = { { "argv", v, vn }, { "uid", "1000", 4 } };
        char msg[80];
        snprintf(msg, sizeof msg, "m%.60s", i < N(evil) ? v : "x");
        struct auth_event e = { 1, 2, "authd", msg, AUTH_INFO, f, 2 };
        CHECK(put(auth_audit_append, &e) == AUTH_OK);
        const char *line = L + line_at[2];
        size_t n = LN - line_at[2], spaces = 0;
        for (size_t k = 0; k + 1 < n; k++) { CHECK(line[k] >= ' ' && line[k] < 0x7F); spaces += line[k] == ' '; }
        CHECK(line[n - 1] == '\n' && spaces == 9);              /* ten fields, one line */
        char buf[300];
        CHECK(auth_audit_get(line, n - 1, "argv", buf, sizeof buf, &len) == AUTH_OK && len == vn && !memcmp(buf, v, vn));
        CHECK(auth_audit_get(line, n - 1, "uid", buf, sizeof buf, &len) == AUTH_OK && len == 4 && !memcmp(buf, "1000", 4));
        CHECK(auth_audit_get(line, n - 1, "msg", buf, sizeof buf, &len) == AUTH_OK && len == strlen(msg) && !memcmp(buf, msg, len));
        CHECK(verify(L, LN, NULL, &H) == AUTH_LOG_GOOD);
    }
}

static void refused(void) {
    new_log(1);
    static const char *const keys[] = { "n", "boot", "wall", "src", "level", "msg", "prev", "h", "", "A", "1a", "a b", "a=b", "a-b",
        "_a", "\xC3\xA9", "a\n", "abcdefghijklmnopqrstuvwxyz0123456" };
    struct auth_head before = H;
    for (size_t i = 0; i < N(keys); i++) {
        struct auth_field f = { keys[i], "v", 1 };
        struct auth_event e = { 1, 2, "authd", "x", AUTH_INFO, &f, 1 };
        CHECK(put(auth_audit_append, &e) == AUTH_EINVAL);
    }
    struct auth_field good[33];
    char names[33][4];
    for (int i = 0; i < 33; i++) { snprintf(names[i], 4, "k%d", i); good[i] = (struct auth_field){ names[i], "v", 1 }; }
    struct auth_event e = { 1, 2, "authd", "x", AUTH_INFO, good, 33 };
    CHECK(put(auth_audit_append, &e) == AUTH_EINVAL);           /* too many */
    good[31].key = "k0"; e.nfields = 32;
    CHECK(put(auth_audit_append, &e) == AUTH_EINVAL);           /* the same twice */
    e.nfields = 0;
    static const char *const srcs[] = { "", "a b", "A", "a=b", "a\n" };
    for (size_t i = 0; i < N(srcs); i++) { e.src = srcs[i]; CHECK(put(auth_audit_append, &e) == AUTH_EINVAL); }
    e.src = "authd";
    static const char *const msgs[] = { "", "log-start", "log-continue" };
    for (size_t i = 0; i < N(msgs); i++) { e.msg = msgs[i]; CHECK(put(auth_audit_append, &e) == AUTH_EINVAL); }
    e.msg = "x";
    e.level = (enum auth_level)4; CHECK(put(auth_audit_append, &e) == AUTH_EINVAL);
    e.level = AUTH_INFO;
    CHECK(put(auth_audit_start, &e) == AUTH_EINVAL);            /* only on an empty chain */
    CHECK(!memcmp(&H, &before, sizeof H));
    good[31].key = "abcdefghijklmnopqrstuvwxyz012345"; e.nfields = 32;
    CHECK(put(auth_audit_append, &e) == AUTH_OK && verify(L, LN, NULL, &H) == AUTH_LOG_GOOD);
    /* no room: nothing moves */
    before = H;
    size_t need = LN - line_at[1], len;
    for (size_t cap = 0; cap <= need; cap++) {
        char *small = exact(L, cap);
        struct auth_head h = before;
        int r = auth_audit_append(&h, &e, small, cap, &len);
        CHECK(r == (cap < need ? AUTH_ESPACE : AUTH_OK));
        CHECK((memcmp(&h, &before, sizeof h) == 0) == (cap < need));
        drop(small, cap);
    }
    memset(&H, 0, sizeof H);
    CHECK(put(auth_audit_append, &e) == AUTH_EINVAL && put(auth_audit_continue, &e) == AUTH_EINVAL);
    H.count = UINT64_MAX;
    CHECK(put(auth_audit_append, &e) == AUTH_EINVAL);
}

/* What someone who can write the file might do. */
static void rehash(char *line, size_t n) {   /* makes one line's own hash right again */
    char *p = line + n - 1 - 64 - 3 - 64 - 6;
    struct auth_sha256 c;
    uint8_t prev[32], h[32];
    CHECK(auth_i_unhex(p + 6, 64, prev, 32) == AUTH_OK);
    auth_sha256_init(&c);
    auth_sha256_update(&c, prev, 32);
    auth_sha256_update(&c, line, (size_t)(p - line));
    auth_sha256_final(&c, h);
    for (int i = 0; i < 32; i++) { char s[3]; snprintf(s, 3, "%02x", h[i]); memcpy(line + n - 1 - 64 + 2 * i, s, 2); }
}
static void tampering(void) {
    static char m[20000];
    new_log(8);
    struct auth_head stored = H;
    /* any byte of any line: that line is named */
    for (size_t i = 0; i < LN; i++)
        for (int bit = 0; bit < 8; bit++) {
            memcpy(m, L, LN);
            m[i] ^= (char)(1 << bit);
            uint64_t line = 1;
            while (line_at[line] <= i) line++;
            CHECK(verify(m, LN, NULL, &stored) == AUTH_LOG_BAD);
            CHECK(C.line == line && C.end.count == line - 1);
        }
    /* a value changed and that line's hash made again: the next line shows it */
    memcpy(m, L, LN);
    char *u = strstr(m, "uid=1003");
    CHECK(u && u - m >= (long)line_at[3] && u - m < (long)line_at[4]);
    u[4] = '0';
    CHECK(verify(m, LN, NULL, &stored) == AUTH_LOG_BAD && BAD(4, AUTH_WHY_HASH));
    rehash(m + line_at[3], line_at[4] - line_at[3]);
    CHECK(verify(m, LN, NULL, &stored) == AUTH_LOG_BAD && BAD(5, AUTH_WHY_PREV));
    /* the last line changed and hashed again: only the stored head shows it */
    memcpy(m, L, LN);
    strstr(m, "uid=1007")[4] = '0';
    rehash(m + line_at[7], line_at[8] - line_at[7]);
    CHECK(verify(m, LN, NULL, NULL) == AUTH_LOG_GOOD);
    CHECK(verify(m, LN, NULL, &stored) == AUTH_LOG_BAD && BAD(8, AUTH_WHY_HEAD));
    /* a line removed, repeated, or swapped with the next */
    for (int i = 0; i < 8; i++) {
        size_t a = line_at[i], b = line_at[i + 1];
        memcpy(m, L, a); memcpy(m + a, L + b, LN - b);
        verify(m, LN - (b - a), NULL, &stored);
        if (i == 0) CHECK(BAD(1, AUTH_WHY_FIRST));
        else if (i == 7) CHECK(C.verdict == AUTH_LOG_CUT && C.end.count == 7);
        else CHECK(BAD((uint64_t)i + 1, AUTH_WHY_NUMBER));
        memcpy(m, L, b); memcpy(m + b, L + a, LN - a);
        verify(m, LN + (b - a), NULL, &stored);
        CHECK(BAD((uint64_t)i + 2, i ? AUTH_WHY_NUMBER : AUTH_WHY_FIRST));
        if (i == 7) continue;
        size_t c = line_at[i + 2];
        memcpy(m, L, a); memcpy(m + a, L + b, c - b); memcpy(m + a + (c - b), L + a, b - a); memcpy(m + c, L + c, LN - c);
        verify(m, LN, NULL, &stored);
        CHECK(BAD((uint64_t)i + 1, i ? AUTH_WHY_NUMBER : AUTH_WHY_FIRST));
    }
    /* the tail cut at every byte */
    for (size_t i = 0; i < LN; i++) {
        uint64_t whole = 0;
        while (whole < 8 && line_at[whole + 1] <= i) whole++;
        enum auth_verdict v = verify(L, i, NULL, &stored);
        CHECK(C.end.count == whole);
        if (i == line_at[whole]) {
            CHECK(v == AUTH_LOG_CUT);
            CHECK(verify(L, i, NULL, NULL) == (i ? AUTH_LOG_GOOD : AUTH_LOG_BAD));
        } else CHECK(BAD(whole + 1, AUTH_WHY_TORN));
    }
    CHECK(verify(L, 0, NULL, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    /* the stored head from every earlier moment: the rest isn't covered */
    for (int k = 1; k <= 8; k++) {
        struct auth_check c;
        auth_audit_verify(L, line_at[k], NULL, NULL, &c);
        CHECK(verify(L, LN, NULL, &c.end) == (k == 8 ? AUTH_LOG_GOOD : AUTH_LOG_AHEAD));
        c.end.hash[0] ^= 1;
        CHECK(verify(L, LN, NULL, &c.end) == AUTH_LOG_BAD && BAD((uint64_t)k, AUTH_WHY_HEAD));
    }
    /* going on after a restart from what the verifier found */
    verify(L, line_at[5], NULL, NULL);
    H = C.end; LN = line_at[5]; nlines = 5;
    struct auth_event e = { 1, 2, "authd", "back", AUTH_INFO, NULL, 0 };
    CHECK(put(auth_audit_append, &e) == AUTH_OK && verify(L, LN, NULL, &H) == AUTH_LOG_GOOD && C.end.count == 6);
}

/* Lines with a right hash that aren't the one spelling. */
static void spelling(void) {
    static const char Z[] = " prev=0000000000000000000000000000000000000000000000000000000000000000"
                            " h=0000000000000000000000000000000000000000000000000000000000000000\n";
    static const struct { const char *r; enum auth_why why; } c[] = {
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start", AUTH_WHY_NONE },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start k=v", AUTH_WHY_NONE },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-starts", AUTH_WHY_FIRST },
        { "n=2 boot=1 wall=1 src=a level=info msg=log-start", AUTH_WHY_FIRST },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-continue", AUTH_WHY_FIRST },
        { "n=0 boot=1 wall=1 src=a level=info msg=log-continue", AUTH_WHY_FIRST },
        { "n=01 boot=1 wall=1 src=a level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=18446744073709551616 wall=1 src=a level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot= wall=1 src=a level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1x src=a level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 wall=1 boot=1 src=a level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=A level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src= level=info msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=debug msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=inf msg=log-start", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log%2Dstart", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start k", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start =v", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start k=%", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start k=%0a", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start k=\x01", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start k=v k=w", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start uid=1 k=w uid=0", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start n=2", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start h=2", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start prev=2", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start  k=v", AUTH_WHY_FORMAT },
        { "n=1 boot=1 wall=1 src=a level=info msg=log-start ", AUTH_WHY_FORMAT },
        { " n=1 boot=1 wall=1 src=a level=info msg=log-start", AUTH_WHY_FORMAT },
        { "", AUTH_WHY_FORMAT } };
    char s[600];
    for (size_t i = 0; i < N(c); i++) {
        size_t n = (size_t)snprintf(s, sizeof s, "%s%s", c[i].r, Z);
        rehash(s, n);
        verify(s, n, NULL, NULL);
        CHECK(C.why == c[i].why && C.line == (c[i].why ? 1 : 0));
        if (C.why != c[i].why) fprintf(stderr, "  %s: %d\n", c[i].r, C.why);
    }
    /* 32 fields yes, 33 no */
    for (int k = 32; k < 34; k++) {
        size_t n = (size_t)snprintf(s, sizeof s, "%s", c[0].r);
        for (int i = 0; i < k; i++) n += (size_t)snprintf(s + n, sizeof s - n, " k%d=", i);
        n += (size_t)snprintf(s + n, sizeof s - n, "%s", Z);
        rehash(s, n);
        CHECK(verify(s, n, NULL, NULL) == (k == 32 ? AUTH_LOG_GOOD : AUTH_LOG_BAD));
    }
    /* a first record that isn't on an empty chain, capital hex, an empty line, short lines */
    size_t n = (size_t)snprintf(s, sizeof s, "%s%s", c[0].r, Z);
    strstr(s, "prev=")[5] = '1';
    rehash(s, n);
    CHECK(verify(s, n, NULL, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FIRST));
    new_log(1);
    memcpy(s, L, LN);
    for (size_t i = LN - 65; i < LN; i++) if (s[i] >= 'a') s[i] -= 32;
    CHECK(verify(s, LN, NULL, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FORMAT));
    L[LN] = '\n';
    CHECK(verify(L, LN + 1, NULL, NULL) == AUTH_LOG_BAD && BAD(2, AUTH_WHY_FORMAT));
    CHECK(verify("\n", 1, NULL, NULL) == AUTH_LOG_BAD && BAD(1, AUTH_WHY_FORMAT));
    for (size_t i = 1; i < 145; i++) {
        memcpy(s, Z + strlen(Z) - (i < strlen(Z) ? i : strlen(Z)), i < strlen(Z) ? i : strlen(Z));
        CHECK(verify(s, i < strlen(Z) ? i : strlen(Z), NULL, NULL) == AUTH_LOG_BAD);
    }
}

int main(void) {
    golden();
    forging();
    refused();
    tampering();
    spelling();
    CHECK_DONE("test_auth_audit");
}
