/* Mutated PHC strings, user databases and audit logs, with fixed seeds.
 * Half of the databases and logs get right checksums again after the
 * change, so the parsers behind the checksums are reached too.
 *
 * Checked every time: the answer is the one spelling of what was read;
 * nothing gets in that wasn't there (no fresh checksum) or that breaks a
 * rule (fresh one); and a change is never silent. */
#include "db_test.h"
#include "golden_users.h"
#include "golden_log.h"

enum { PHC_ROUNDS = 1000000, DB_ROUNDS = 300000, LOG_ROUNDS = 300000 };
static unsigned long accepted[3], uncovered;

static const char *const words[] = { "$", "=", ",", " ", "\n", "0", "10", "1000", "999", "4294967296", "%", "%00", "%0A", "%20", "end", "next=", "file=",
    "user", "uid=", "hash=!", "hash=", "groups=", "$argon2id$v=19$", "m=", "t=", "p=1", "/", "..", "A", "admin", "root", "sum=", " h=",
    " prev=", "msg=log-start", "msg=log-continue", "n=", "-", "\x80", "\xFF", "=v", " k=v" };

/* One to four small changes in s (room for cap bytes). */
static size_t mutate(char *s, size_t n, size_t cap) {
    for (uint32_t k = rnd(4) + 1; k; k--) {
        size_t at = rnd((uint32_t)n + 1), len;
        switch (rnd(7)) {
        case 0: if (at < n) s[at] ^= (char)(1 << rnd(8)); break;
        case 1: if (at < n) s[at] = (char)rnd(256); break;
        case 2:                                  /* a piece lost */
            len = rnd(12) + 1; if (rnd(20) == 0) len = rnd(400);
            if (len > n - at) len = n - at;
            memmove(s + at, s + at + len, n - at - len); n -= len; break;
        case 3: case 4: {                        /* a word put in */
            const char *w = words[rnd(N(words))];
            len = strlen(w);
            if (n + len > cap) break;
            memmove(s + at + len, s + at, n - at); memcpy(s + at, w, len); n += len; break;
        }
        case 5: {                                /* a piece copied elsewhere */
            size_t from = rnd((uint32_t)n + 1);
            len = rnd(rnd(6) ? 20 : 500);
            if (len > n - from) len = n - from;
            if (len > n - at) len = n - at;
            memmove(s + at, s + from, len); break;
        }
        default: if (rnd(8) == 0) n = at; break;
        }
    }
    return n;
}

static void phc(void) {
    static const char *const seeds[] = { T_PHC, "$argon2id$v=19$m=65536,t=3,p=4$AAAAAAAAAAA$AAAAAAAAAAAAAAAA",
        "$argon2id$v=19$m=131072,t=4,p=16$c2FsdHNhbHRzYWx0$MDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIzNDU2Nzg5MDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIzNDU2Nzg5MDEyMw" };
    char s[400], back[AUTH_PHC_MAX];
    for (int i = 0; i < PHC_ROUNDS; i++) {
        const char *seed = seeds[rnd(3)];
        size_t n = strlen(seed), len;
        memcpy(s, seed, n);
        n = mutate(s, n, sizeof s);
        char *e = exact(s, n);
        struct auth_phc h;
        int r = auth_phc_parse(e, n, &h);
        if (r == AUTH_OK) {
            accepted[0]++;
            CHECK(h.cost.m <= AUTH_M_MAX && h.cost.t <= AUTH_T_MAX && h.cost.p <= AUTH_P_MAX);
            CHECK((uint64_t)h.cost.m * h.cost.t <= AUTH_WORK_MAX && auth_argon2_blocks(&h.cost));
            CHECK(auth_phc_format(&h, back, sizeof back, &len) == AUTH_OK && len == n && !memcmp(back, s, n));
        } else CHECK((r == AUTH_EFORMAT || r == AUTH_ELIMIT) && all_zero(&h, sizeof h));
        drop(e, n);
    }
}

static void databases(void) {
    static struct auth_user good[3], u[6];
    static char s[6000], sealed[8000], back[8000];
    size_t gn = sizeof golden_full - 1, pn = sizeof golden_public - 1;
    struct auth_db g, d;
    CHECK(auth_db_parse(&g, good, 3, golden_full, gn) == AUTH_OK);
    for (int i = 0; i < DB_ROUNDS; i++) {
        int public = rnd(8) == 0, fresh = rnd(2);
        size_t n = public ? pn : gn, len;
        const char *from = public ? golden_public : golden_full;
        memcpy(s, from, n);
        n = mutate(s, n, sizeof s);
        const char *text = s;
        if (fresh) { n = seal(s, n, sealed, sizeof sealed); text = sealed; }
        int changed = n != (public ? pn : gn) || memcmp(text, from, n);
        char *e = exact(text, n);
        int r = auth_db_parse(&d, u, 6, e, n);
        CHECK(d.n <= 6 && (r == AUTH_OK || r == AUTH_EDAMAGED || d.n == 0));
        CHECK((r == AUTH_EDAMAGED) == (d.bad_lines || d.bad_end));
        CHECK((r == AUTH_OK || r == AUTH_EDAMAGED) == !d.unread);
        for (uint32_t k = 0; k < d.n; k++) CHECK(u[k].uid <= d.max_uid);
        CHECK(!d.next || (d.next > d.max_uid && d.next >= 1000 && d.next <= AUTH_UID_NONE_LEFT));
        if (r == AUTH_OK) CHECK(d.next);
        if (!fresh) CHECK(!d.next || d.next == 1005);
        if (!fresh && changed) CHECK(r != AUTH_OK);
        for (uint32_t k = 0; k < d.n; k++) {
            CHECK(auth_user_ok(&u[k]) && auth_db_by_uid(&d, u[k].uid) == &u[k]);
            CHECK(auth_db_by_name(&d, u[k].name, strlen(u[k].name)) == &u[k]);
            if (fresh || d.kind == AUTH_DB_PUBLIC) continue;
            uint32_t j = 0;
            while (j < 3 && memcmp(&good[j], &u[k], sizeof u[k])) j++;
            CHECK(j < 3);
        }
        if (r == AUTH_OK) {
            accepted[1]++;
            CHECK(auth_db_write(&d, (int)d.kind, back, sizeof back, &len) == AUTH_OK && len == n && !memcmp(back, text, n));
        } else if (r == AUTH_EDAMAGED) {
            CHECK(auth_db_write(&d, (int)d.kind, back, sizeof back, &len) == AUTH_EDAMAGED);
            auth_db_drop_damage(&d);
            CHECK(auth_db_write(&d, (int)d.kind, back, sizeof back, &len) == (d.next ? AUTH_OK : AUTH_EDAMAGED));
        }
        drop(e, n);
        if (check_failures) return;
    }
}

/* Makes every line's prev and h right again, where a line still ends in
 * something like them. */
static size_t rechain(char *s, size_t n) {
    static const char hex[] = "0123456789abcdef";
    uint8_t prev[32] = { 0 };
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') e++;
        if (e < n && e - i > 137) {
            char *p = s + e - 137;
            struct auth_sha256 c;
            memcpy(p, " prev=", 6);
            memcpy(p + 70, " h=", 3);
            for (int k = 0; k < 32; k++) { p[6 + 2 * k] = hex[prev[k] >> 4]; p[7 + 2 * k] = hex[prev[k] & 15]; }
            auth_sha256_init(&c);
            auth_sha256_update(&c, prev, 32);
            auth_sha256_update(&c, s + i, e - 137 - i);
            auth_sha256_final(&c, prev);
            for (int k = 0; k < 32; k++) { p[73 + 2 * k] = hex[prev[k] >> 4]; p[74 + 2 * k] = hex[prev[k] & 15]; }
        }
        i = e + 1;
    }
    return n;
}

static void logs(void) {
    static char s[4000];
    static const struct { const char *text; size_t n; } seeds[2] = {
        { golden_one, sizeof golden_one - 1 }, { golden_two, sizeof golden_two - 1 } };
    size_t len;
    struct auth_check c, wholes[2];
    for (int i = 0; i < 2; i++) CHECK(auth_audit_verify(seeds[i].text, seeds[i].n, NULL, NULL, &wholes[i]) == AUTH_LOG_GOOD);
    for (int i = 0; i < LOG_ROUNDS; i++) {
        int fresh = rnd(2), which = rnd(4) == 0;
        const char *seed = seeds[which].text;
        size_t gn = seeds[which].n;
        struct auth_head end = wholes[which].end;
        memcpy(s, seed, gn);
        size_t n = mutate(s, gn, sizeof s);
        if (fresh) n = rechain(s, n);
        size_t same = 0;                          /* the first changed byte's line */
        uint64_t line = 1;
        while (same < n && same < gn && s[same] == seed[same]) line += s[same++] == '\n';
        int changed = n != gn || same != gn;
        char *e = exact(s, n);
        enum auth_verdict v = auth_audit_verify(e, n, NULL, &end, &c);
        if (!changed) CHECK(v == AUTH_LOG_GOOD);
        else {
            CHECK(v != AUTH_LOG_GOOD);            /* with the stored head nothing passes */
            if (!fresh && v == AUTH_LOG_BAD) CHECK(c.line == line);
            if (!fresh) CHECK(v == AUTH_LOG_BAD || (v == AUTH_LOG_CUT && same == n));
        }
        /* A stored head from before this file, by the first record's own
         * number, never gets GOOD, CUT or AHEAD. */
        struct auth_head early = { rnd(6), { 0 } };
        uint64_t first = 0;
        for (size_t k = 2; k < n && k < 12 && s[k] >= '0' && s[k] <= '9'; k++) first = first * 10 + (uint64_t)(s[k] - '0');
        v = auth_audit_verify(e, n, NULL, &early, &c);
        if (v == AUTH_LOG_UNCOVERED) uncovered++;
        CHECK(v == AUTH_LOG_BAD || (v == AUTH_LOG_UNCOVERED) == (early.count + 1 < first));
        /* without it, only a chain made again can */
        v = auth_audit_verify(e, n, NULL, NULL, &c);
        if (v == AUTH_LOG_GOOD) {
            accepted[2]++;
            CHECK(fresh || same == n);
            struct auth_event ev = { 1, 2, "authd", "x", AUTH_INFO, NULL, 0 };
            char room[400];
            CHECK(auth_audit_append(&c.end, &ev, room, sizeof room, &len) == AUTH_OK);
        }
        char val[300];
        int r = auth_audit_get(e, n, words[rnd(N(words))], val, sizeof val, &len);
        CHECK(r <= 0);
        r = auth_audit_get(e, n, "argv", val, sizeof val, &len);
        CHECK(r != AUTH_OK || len <= sizeof val);
        drop(e, n);
        if (check_failures) return;
    }
}

int main(void) {
    phc();
    databases();
    logs();
    printf("fuzz_auth: accepted %lu PHC strings, %lu databases, %lu logs\n", accepted[0], accepted[1], accepted[2]);
    CHECK(accepted[0] > 10000 && accepted[1] > 1000 && accepted[2] > 1000 && uncovered > 1000);
    CHECK_DONE("fuzz_auth");
}
