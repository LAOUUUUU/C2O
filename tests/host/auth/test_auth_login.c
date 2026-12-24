/* Choosing a password, checking a login, and slowing down guesses. */
#include <time.h>
#include "db_test.h"

static struct auth_block mem[4096];
static const struct auth_params cheap = { 16, 1, 1 }, dearer = { 32, 2, 1 };
static const uint8_t salt[] = "0123456789abcdef";

/* ---- policy ---- */
static int listed(void *ctx, const char *pw, size_t n) {
    ++*(int *)ctx;
    return n == 8 && !memcmp(pw, "aaaaaaaa", 8);
}
static int broken_list(void *ctx, const char *pw, size_t n) { (void)ctx; (void)pw; (void)n; return -1; }
static int nothing(void *ctx, const char *pw, size_t n) { (void)ctx; (void)pw; (void)n; return 0; }
static enum auth_pw pol(const char *s, size_t n) {
    char *e = exact(s, n);
    enum auth_pw r = auth_policy(e, n, nothing, NULL);
    drop(e, n);
    return r;
}
#define POL(s) pol(s, sizeof(s) - 1)
static void policy(void) {
    int asked = 0;
    CHECK(POL("") == AUTH_PW_SHORT);
    CHECK(POL("1234567") == AUTH_PW_SHORT);
    CHECK(POL("12345678") == AUTH_PW_OK);
    CHECK(POL("        ") == AUTH_PW_OK);                   /* no composition rules */
    CHECK(POL("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9") == AUTH_PW_SHORT);   /* 8 bytes, 4 characters */
    CHECK(POL("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80" "abcde") == AUTH_PW_OK);
    CHECK(POL("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80" "abcd") == AUTH_PW_SHORT);
    CHECK(pol("abcdefgh\0", 9) == AUTH_PW_TEXT);
    CHECK(POL("abcdefgh\n") == AUTH_PW_TEXT && POL("abcdefgh\x1F") == AUTH_PW_TEXT && POL("abcdefgh\x7F") == AUTH_PW_TEXT);
    CHECK(POL("abcdefgh\xC2\x9F") == AUTH_PW_TEXT && POL("abcdefgh\xC2\xA0") == AUTH_PW_OK);
    CHECK(POL("abcdefgh\xFF") == AUTH_PW_TEXT && POL("abcdefgh\xC3") == AUTH_PW_TEXT);
    CHECK(POL("abcdefgh\xE2\x82") == AUTH_PW_TEXT && POL("abcdefgh\xC0\x80") == AUTH_PW_TEXT);
    CHECK(POL("abcdefgh\xE0\x9F\xBF") == AUTH_PW_TEXT && POL("abcdefgh\xE0\xA0\x80") == AUTH_PW_OK);
    CHECK(POL("abcdefgh\xED\xA0\x80") == AUTH_PW_TEXT && POL("abcdefgh\xED\x9F\xBF") == AUTH_PW_OK);
    CHECK(POL("abcdefgh\xF0\x8F\xBF\xBF") == AUTH_PW_TEXT && POL("abcdefgh\xF0\x90\x80\x80") == AUTH_PW_OK);
    CHECK(POL("abcdefgh\xF4\x90\x80\x80") == AUTH_PW_TEXT && POL("abcdefgh\xF4\x8F\xBF\xBF") == AUTH_PW_OK);
    CHECK(POL("abcdefgh\xF5\x80\x80\x80") == AUTH_PW_TEXT && POL("abcdefgh\x80") == AUTH_PW_TEXT);
    char s[1100];
    for (size_t i = 0; i < sizeof s; i++) s[i] = i % 4 ? (char)0x80 : (char)0xF0;
    for (size_t i = 0; i < sizeof s; i += 4) s[i + 1] = (char)0x9F;
    CHECK(pol(s, 256 * 4) == AUTH_PW_OK);
    CHECK(pol(s, 257 * 4) == AUTH_PW_LONG);
    memset(s, 'a', sizeof s);
    CHECK(pol(s, 64) == AUTH_PW_OK && pol(s, 256) == AUTH_PW_OK && pol(s, 257) == AUTH_PW_LONG && pol(s, 1100) == AUTH_PW_LONG);
    CHECK(auth_policy("aaaaaaaa", 8, listed, &asked) == AUTH_PW_BLOCKED && asked == 1);
    CHECK(auth_policy("aaaaaaaaa", 9, listed, &asked) == AUTH_PW_OK && asked == 2);
    CHECK(auth_policy("aaaaaaa", 7, listed, &asked) == AUTH_PW_SHORT && asked == 2);   /* not asked for nothing */
    CHECK(auth_policy("aaaaaaaaa", 9, broken_list, NULL) == AUTH_PW_NO_LIST);
    /* no list at all is no reason to accept anything */
    CHECK(auth_policy("aaaaaaaaa", 9, NULL, NULL) == AUTH_PW_NO_LIST);
    CHECK(auth_policy("aaaaaaa", 7, NULL, NULL) == AUTH_PW_SHORT);
}

/* ---- login ---- */
static struct auth_user U[5];
static struct auth_db D = { .user = U, .cap = 5, .n = 5 };

static void person(int i, const char *name, uint32_t uid, const struct auth_params *cost, const char *pw) {
    memset(&U[i], 0, sizeof U[i]);
    snprintf(U[i].name, sizeof U[i].name, "%s", name);
    snprintf(U[i].home, sizeof U[i].home, "/home/%s", name);
    snprintf(U[i].shell, sizeof U[i].shell, "/bin/sh");
    U[i].uid = U[i].gid = uid;
    if (!pw) return;
    U[i].has_hash = 1;
    CHECK(auth_password_set(cost, pw, strlen(pw), salt, mem, N(mem), &U[i].hash) == AUTH_OK);
}
/* Runs a login and also checks that a full hash was done over the memory. */
static int rehash;
static int try(const char *name, const char *pw, uint32_t used_blocks) {
    char *e = exact(pw, strlen(pw));
    memset(mem, 0xAA, sizeof mem);
    rehash = 7;
    int r = auth_login(&D, &cheap, name, strlen(name), e, strlen(pw), mem, N(mem), &rehash);
    drop(e, strlen(pw));
    CHECK(all_zero(mem, used_blocks * sizeof mem[0]));
    CHECK(((uint8_t *)&mem[used_blocks])[0] == 0xAA);
    CHECK(r == 1 || rehash == 0);
    return r;
}

static void login(void) {
    person(0, "anna", 1000, &cheap, "anna's long password");
    person(1, "bo", 1001, &dearer, "bo's password");
    person(2, "cleo", 1002, NULL, NULL);
    person(3, "netd", 5, NULL, NULL);
    person(4, "dan", 1004, &cheap, "12345678");
    CHECK(try("anna", "anna's long password", 16) == 1 && rehash == 0);
    CHECK(try("bo", "bo's password", 32) == 1 && rehash == 0);   /* dearer than now: kept */
    CHECK(auth_login(&D, &dearer, "anna", 4, "anna's long password", 20, mem, N(mem), &rehash) == 1 && rehash == 1);
    CHECK(try("dan", "12345678", 16) == 1);
    CHECK(try("anna", "anna's long passwore", 16) == 0);
    CHECK(try("anna", "anna's long passwor", 16) == 0);
    CHECK(try("anna", "anna's long password ", 16) == 0);
    CHECK(try("anna", "", 16) == 0);
    CHECK(try("anna", "bo's password", 16) == 0);
    CHECK(try("bo", "anna's long password", 32) == 0);
    /* unknown, without a password, a service, a name no user can have */
    CHECK(try("zoe", "anna's long password", 16) == 0);
    CHECK(try("cleo", "", 16) == 0 && try("cleo", "x", 16) == 0);
    CHECK(try("netd", "", 16) == 0);
    CHECK(try("root", "", 16) == 0 && try("", "", 16) == 0 && try("ANNA", "anna's long password", 16) == 0);
    CHECK(auth_login(&D, &cheap, "anna\0", 5, "anna's long password", 20, mem, N(mem), &rehash) == 0);
    /* disabled: like an account without a password */
    U[0].disabled = 1;
    CHECK(try("anna", "anna's long password", 16) == 0);
    U[0].disabled = 0;
    CHECK(try("anna", "anna's long password", 16) == 1);
    /* a record whose hash is what the stand-in's is */
    memset(U[4].hash.hash, 0, 32);
    CHECK(try("dan", "12345678", 16) == 0);
    /* too long: refused for everyone alike, before any work */
    static char longpw[AUTH_PW_BYTES + 1];
    memset(longpw, 'a', sizeof longpw);
    CHECK(auth_login(&D, &cheap, "anna", 4, longpw, sizeof longpw, mem, N(mem), &rehash) == 0);
    CHECK(auth_login(&D, &cheap, "zoe", 3, longpw, sizeof longpw, mem, N(mem), &rehash) == 0);
    CHECK(auth_password_set(&cheap, longpw, sizeof longpw, salt, mem, N(mem), &U[4].hash) == AUTH_EINVAL);
    CHECK(auth_password_set(&cheap, longpw, AUTH_PW_BYTES, salt, mem, N(mem), &U[4].hash) == AUTH_OK);
    CHECK(auth_login(&D, &cheap, "dan", 3, longpw, AUTH_PW_BYTES, mem, N(mem), &rehash) == 1);

    /* What can't work, can't work for any name: no hint about who exists. */
    CHECK(auth_login_blocks(&D, &cheap) == 32);
    CHECK(auth_login_blocks(&D, &(struct auth_params){ 100, 1, 1 }) == 100);
    static const char *const names[] = { "anna", "bo", "zoe" };
    for (size_t i = 0; i < N(names); i++) {
        CHECK(auth_login(&D, &cheap, names[i], strlen(names[i]), "x", 1, mem, 31, &rehash) == AUTH_ESPACE);
        CHECK(auth_login(&D, &(struct auth_params){ 7, 1, 1 }, names[i], strlen(names[i]), "x", 1, mem, 99, &rehash) == AUTH_EINVAL);
        D.kind = AUTH_DB_PUBLIC;
        CHECK(auth_login(&D, &cheap, names[i], strlen(names[i]), "x", 1, mem, 99, &rehash) == AUTH_EINVAL);
        D.kind = AUTH_DB_FULL;
        D.unread = 1;
        CHECK(auth_login(&D, &cheap, names[i], strlen(names[i]), "x", 1, mem, 99, &rehash) == AUTH_EINVAL);
        D.unread = 0;
    }
    CHECK(auth_login(&D, &cheap, "anna", 4, "anna's long password", 20, mem, 32, &rehash) == 1);

    /* the new record */
    struct auth_phc h;
    CHECK(auth_password_set(&dearer, "pw", 2, salt, mem, N(mem), &h) == AUTH_OK);
    CHECK(h.saltlen == 16 && !memcmp(h.salt, salt, 16) && h.hashlen == 32 && h.cost.m == 32 && h.cost.t == 2 && h.cost.p == 1);
    CHECK(auth_password_set(&dearer, "pw", 2, salt, mem, 31, &h) == AUTH_ESPACE && all_zero(&h, sizeof h));
    CHECK(auth_password_set(&(struct auth_params){ AUTH_M_MAX + 1, 1, 1 }, "pw", 2, salt, mem, N(mem), &h) == AUTH_ELIMIT);

    CHECK(!auth_needs_rehash(&U[0].hash, &cheap) && auth_needs_rehash(&U[0].hash, &dearer));
    CHECK(auth_needs_rehash(&U[0].hash, &(struct auth_params){ 16, 2, 1 }));
    CHECK(auth_needs_rehash(&U[0].hash, &(struct auth_params){ 16, 1, 2 }));
    CHECK(auth_needs_rehash(&U[0].hash, &(struct auth_params){ 17, 1, 1 }));
    /* never to something weaker, unless the record is below the small cost */
    static const struct { struct auth_params rec; const struct auth_params *now; int want; } r[] = {
        { { 65536, 3, 4 }, &auth_params_large, 0 }, { { 19456, 2, 1 }, &auth_params_small, 0 },
        { { 65536, 3, 4 }, &auth_params_small, 0 }, { { 19456, 2, 1 }, &auth_params_large, 1 },
        { { 65536, 3, 1 }, &auth_params_large, 1 }, { { 65536, 4, 4 }, &auth_params_large, 0 },
        { { 131072, 1, 1 }, &auth_params_large, 0 }, { { 65536, 2, 4 }, &auth_params_large, 1 },
        { { 65537, 3, 4 }, &auth_params_large, 0 }, { { 19456, 16, 1 }, &auth_params_small, 0 },
        { { 47104, 1, 1 }, &auth_params_small, 0 }, { { 47104, 1, 1 }, &auth_params_large, 1 },
        { { 38912, 1, 1 }, &auth_params_small, 0 }, { { 38911, 1, 1 }, &auth_params_small, 1 },
        { { 19455, 16, 1 }, &auth_params_small, 1 }, { { 8, 16, 1 }, &auth_params_large, 1 },
        { { 32, 2, 1 }, &cheap, 0 }, { { 16, 2, 1 }, &cheap, 0 }, { { 17, 1, 1 }, &cheap, 0 } };
    for (size_t i = 0; i < N(r); i++) {
        h = (struct auth_phc){ .cost = r[i].rec, .saltlen = 16, .hashlen = 32 };
        CHECK(auth_needs_rehash(&h, r[i].now) == r[i].want);
        if (auth_needs_rehash(&h, r[i].now) != r[i].want) fprintf(stderr, "  case %zu\n", i);
    }
    h = U[0].hash; h.saltlen = 15; CHECK(auth_needs_rehash(&h, &cheap));
    h = U[0].hash; h.hashlen = 31; CHECK(auth_needs_rehash(&h, &cheap));
    h = U[0].hash; h.hashlen = 64; CHECK(!auth_needs_rehash(&h, &cheap));
    h.cost.m = 17; h.saltlen = 8; CHECK(!auth_needs_rehash(&h, &cheap));
}

/* A login for a name that exists takes as long as for one that doesn't:
 * the best of several runs each, tried again if the machine was busy. */
static double best(const char *name, const struct auth_params *cost) {
    double b = 1e9;
    for (int i = 0; i < 7; i++) {
        struct timespec s, e;
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &s);
        CHECK(auth_login(&D, cost, name, strlen(name), "guess", 5, mem, N(mem), &rehash) == 0);
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &e);
        double t = (double)(e.tv_sec - s.tv_sec) + (double)(e.tv_nsec - s.tv_nsec) * 1e-9;
        if (t < b) b = t;
    }
    return b;
}
static void same_cost(void) {
    static const struct auth_params cost = { 1024, 2, 1 };
    person(0, "anna", 1000, &cost, "anna's long password");
    int ok = 0;
    for (int i = 0; i < 5 && !ok; i++) {
        double known = best("anna", &cost), unknown = best("zoe", &cost), empty = best("cleo", &cost);
        ok = unknown > known * 0.8 && unknown < known * 1.25 && empty > known * 0.8 && empty < known * 1.25;
    }
    CHECK(ok);
}

/* ---- throttling ---- */
#define S AUTH_SECOND
static struct auth_try P[6], Q[4];
static struct auth_throttle H;
static uint64_t wait_ns;
static enum auth_gate ask(uint64_t src, const char *name, uint64_t now) {
    wait_ns = 77;
    enum auth_gate g = auth_throttle_ask(&H, src, name, strlen(name), now, &wait_ns);
    CHECK((g == AUTH_GO) == (wait_ns == 0));
    return g;
}
static void tell(uint64_t src, const char *name, uint64_t now, int yes) {
    auth_throttle_tell(&H, src, name, strlen(name), now, yes);
}
static void fresh(void) {
    memset(P, 0xAA, sizeof P); memset(Q, 0xAA, sizeof Q);
    CHECK(auth_throttle_init(&H, P, N(P), Q, N(Q)) == AUTH_OK);
}

static void delays(void) {
    static const uint64_t want[] = { 1, 2, 4, 8, 16, 30, 30, 30 };
    fresh();
    uint64_t now = 5 * S;
    CHECK(ask(7, "anna", now) == AUTH_GO);
    for (size_t i = 0; i < N(want); i++) {
        tell(7, "anna", now, 0);
        CHECK(ask(7, "anna", now) == AUTH_WAIT && wait_ns == want[i] * S);
        CHECK(ask(7, "anna", now + want[i] * S - 1) == AUTH_WAIT && wait_ns == 1);
        /* the same source with another name, the same name from the console */
        CHECK(ask(7, "bo", now) == AUTH_GO && ask(AUTH_CONSOLE, "anna", now) == AUTH_GO);
        now += want[i] * S;
        CHECK(ask(7, "anna", now) == AUTH_GO);
    }
    /* a yes clears it */
    tell(7, "anna", now, 1);
    CHECK(ask(7, "anna", now) == AUTH_GO);
    tell(7, "anna", now, 0);
    CHECK(ask(7, "anna", now) == AUTH_WAIT && wait_ns == 1 * S);
    /* a yes for someone else doesn't */
    tell(7, "anna", now, 0);
    tell(7, "bo", now, 1);
    CHECK(ask(7, "anna", now) == AUTH_WAIT && wait_ns == 2 * S);
    /* forgotten after a quiet time, not before */
    fresh();
    tell(7, "anna", 0, 0); tell(7, "anna", 1 * S, 0);           /* wait until 3 s */
    H.now = 0;
    tell(7, "anna", 3 * S + AUTH_FORGET_TIME - 1, 0);
    CHECK(ask(7, "anna", 0) == AUTH_WAIT && wait_ns == 4 * S);
    tell(7, "anna", 7 * S + 2 * AUTH_FORGET_TIME - 1, 0);
    CHECK(ask(7, "anna", 0) == AUTH_WAIT && wait_ns == 1 * S);
    /* a clock that goes back doesn't lengthen or shorten a wait */
    fresh();
    tell(7, "anna", 100 * S, 0);
    CHECK(ask(7, "anna", 3) == AUTH_WAIT && wait_ns == 1 * S);
    CHECK(ask(7, "anna", 101 * S) == AUTH_GO && ask(7, "anna", 3) == AUTH_GO);
    /* the end of time */
    tell(7, "anna", UINT64_MAX - 1, 0);
    CHECK(ask(7, "anna", UINT64_MAX - 1) == AUTH_WAIT && wait_ns == 1);
}

static void locks(void) {
    fresh();
    uint64_t now = 0;
    for (int i = 0; i < AUTH_LOCK_FAILS; i++) {
        CHECK(ask(7, "anna", now) == AUTH_GO);
        tell(7, "anna", now, 0);
        if (i < AUTH_LOCK_FAILS - 1) { CHECK(ask(7, "bo", now) == AUTH_GO); CHECK(ask(7, "anna", now) == AUTH_WAIT); now += wait_ns; }
    }
    CHECK(ask(7, "anna", now) == AUTH_LOCKED && wait_ns == AUTH_LOCK_TIME);
    CHECK(ask(7, "bo", now) == AUTH_LOCKED);                    /* the whole source */
    CHECK(ask(AUTH_CONSOLE, "anna", now) == AUTH_GO);           /* and nobody else */
    CHECK(ask(8, "anna", now) == AUTH_GO);
    CHECK(ask(7, "anna", now + AUTH_LOCK_TIME - 1) == AUTH_LOCKED && wait_ns == 1);
    now += AUTH_LOCK_TIME;
    CHECK(ask(7, "anna", now) == AUTH_GO && ask(7, "bo", now) == AUTH_GO);
    tell(7, "bo", now, 0);                                      /* the count began again */
    CHECK(ask(7, "bo", now) == AUTH_WAIT);
    /* over many names, and with a yes for the attacker's own account mixed
     * in, it still comes to a lock */
    fresh();
    char name[8];
    int i;
    for (i = 0; i < 500 && ask(9, "x", now) != AUTH_LOCKED; i++) {
        snprintf(name, sizeof name, "u%d", i);
        tell(9, name, now, 0);
        tell(9, "me", now, 1);
    }
    CHECK(i == AUTH_LOCK_FAILS);
    /* one's own mistakes are forgiven by one's own yes */
    fresh();
    for (i = 0; i < 300; i++) { tell(9, "me", now, 0); tell(9, "me", now, 1); CHECK(ask(9, "me", now) == AUTH_GO); }
    /* the console can lock too, for itself only */
    fresh();
    for (i = 0; i < 100; i++) tell(AUTH_CONSOLE, "anna", now, 0);
    CHECK(ask(AUTH_CONSOLE, "anna", now) == AUTH_LOCKED && ask(1, "anna", now) == AUTH_GO);
    /* a source's count is forgotten after a quiet time too */
    fresh();
    for (i = 0; i < 99; i++) tell(5, "anna", now, 0);
    tell(5, "bo", now + AUTH_FORGET_TIME + 30 * S, 0);
    CHECK(ask(5, "cleo", 0) == AUTH_GO);
    /* and that time runs from the longest delay, not from the last failure:
     * a first try at another name must not bring it forward */
    for (int late = 0; late < 2; late++) {
        fresh();
        for (i = 0; i < 98; i++) tell(5, "anna", 0, 0);
        tell(5, "bo", 0, 0);
        tell(5, "cleo", 30 * S + AUTH_FORGET_TIME - (late ? 0 : 1), 0);
        CHECK(ask(5, "dan", 0) == (late ? AUTH_GO : AUTH_LOCKED));
    }
}

/* After a lock everything about the source starts afresh, its accounts too:
 * a yes can't take back failures from before it. */
static void afresh(void) {
    fresh();
    for (int i = 0; i < 98; i++) tell(7, "me", 0, 0);
    tell(7, "x", 0, 0); tell(7, "x", 0, 0);
    CHECK(ask(7, "bo", AUTH_LOCK_TIME - 1) == AUTH_LOCKED && ask(7, "me", AUTH_LOCK_TIME) == AUTH_GO);
    uint64_t now = AUTH_LOCK_TIME + S;
    for (int i = 0; i < 98; i++) tell(7, "bo", now, 0);
    tell(7, "me", now, 1);
    tell(7, "x", now, 0);
    CHECK(ask(7, "cleo", now) == AUTH_GO);
    tell(7, "x", now, 0);
    CHECK(ask(7, "cleo", now) == AUTH_LOCKED);
}

static void ending(void) {
    fresh();
    for (int i = 0; i < 100; i++) { tell(7, "anna", 0, 0); tell(8, "anna", 0, 0); }
    tell(8, "bo", 0, 0);
    for (int i = 0; i < 100; i++) tell(9, "bo", 0, 0);
    CHECK(ask(50, "bo", 0) == AUTH_LOCKED);                     /* no place for a new one */
    auth_throttle_end(&H, 7);
    CHECK(ask(50, "bo", 0) == AUTH_GO);
    for (uint32_t i = 0; i < N(P); i++) CHECK(!P[i].used || P[i].source != 7);
    CHECK(ask(8, "x", 0) == AUTH_LOCKED && ask(9, "x", 0) == AUTH_LOCKED);
    uint32_t left = 0;
    for (uint32_t i = 0; i < N(P); i++) left += P[i].used;
    CHECK(left == 3);
    auth_throttle_end(&H, 7);                                   /* twice, or never seen */
    auth_throttle_end(&H, 1234);
    CHECK(ask(8, "x", 0) == AUTH_LOCKED);
    /* the console stays, with its failures */
    tell(AUTH_CONSOLE, "bo", 0, 0);
    auth_throttle_end(&H, AUTH_CONSOLE);
    CHECK(ask(AUTH_CONSOLE, "bo", 0) == AUTH_WAIT);
    for (int i = 0; i < 100; i++) tell(AUTH_CONSOLE, "anna", 0, 0);
    auth_throttle_end(&H, AUTH_CONSOLE);
    CHECK(ask(AUTH_CONSOLE, "anna", 0) == AUTH_LOCKED);
}

static void full_tables(void) {
    fresh();
    /* one source floods the pair table: its serious entry stays */
    for (int i = 0; i < 4; i++) tell(7, "anna", 0, 0);
    char name[8];
    for (int i = 0; i < 50; i++) { snprintf(name, sizeof name, "f%d", i); tell(7, name, 1, 0); }
    CHECK(ask(7, "anna", 1) == AUTH_WAIT && wait_ns == 8 * S - 1);
    CHECK(ask(7, "f49", 1) == AUTH_WAIT);                       /* the newest is known */
    /* of equals the oldest goes */
    fresh();
    for (int i = 0; i < 7; i++) { snprintf(name, sizeof name, "f%d", i); tell(7, name, (uint64_t)i, 0); }
    CHECK(ask(7, "f0", 6) == AUTH_GO);
    for (int i = 1; i < 7; i++) { snprintf(name, sizeof name, "f%d", i); CHECK(ask(7, name, 6) == AUTH_WAIT); }
    /* many sources: the locked one stays locked, the console always counts */
    fresh();
    for (int i = 0; i < 100; i++) tell(7, "anna", 0, 0);
    for (int i = 0; i < 60; i++) tell(AUTH_CONSOLE, "anna", 0, 0);
    for (uint64_t s = 100; s < 200; s++) tell(s, "bo", 0, 0);
    CHECK(ask(7, "bo", 0) == AUTH_LOCKED);
    for (int i = 0; i < 39; i++) tell(AUTH_CONSOLE, "anna", 0, 0);
    CHECK(ask(AUTH_CONSOLE, "cleo", 0) == AUTH_GO);
    tell(AUTH_CONSOLE, "anna", 0, 0);
    CHECK(ask(AUTH_CONSOLE, "cleo", 0) == AUTH_LOCKED);
    /* every other place locked: a new source is refused, the console isn't */
    fresh();
    for (uint64_t s = 1; s < 4; s++) for (int i = 0; i < 100; i++) tell(s, "anna", 0, 0);
    CHECK(ask(50, "bo", 0) == AUTH_LOCKED && wait_ns == AUTH_LOCK_TIME);
    tell(50, "bo", 0, 0);                                       /* must not push a locked one out */
    for (uint64_t s = 1; s < 4; s++) CHECK(ask(s, "bo", 0) == AUTH_LOCKED);
    CHECK(ask(AUTH_CONSOLE, "anna", 0) == AUTH_GO);
    CHECK(ask(50, "bo", AUTH_LOCK_TIME) == AUTH_GO);
    CHECK(auth_throttle_init(&H, P, 0, Q, 4) == AUTH_EINVAL && auth_throttle_init(&H, P, 1, Q, 1) == AUTH_EINVAL);
    CHECK(auth_throttle_init(&H, P, 1, Q, 2) == AUTH_OK);
    tell(3, "anna", 0, 0);
    CHECK(ask(3, "anna", 0) == AUTH_WAIT);
}

/* Against the rules in words, worked out from the whole history each time:
 *  - The n-th failure in a row of one account from one source brings a delay
 *    of 1, 2, 4, 8, 16, 30, 30... seconds.
 *  - 100 failures of a source lock it for 15 minutes; then it starts afresh,
 *    and so does every account tried from it.
 *  - A yes takes back the failures of that account that still count.
 *  - Failures stop counting when 15 minutes have gone by since the end of
 *    the last delay to end (the account's own, or any of the source's). */
struct event { uint64_t source, at, delay_end; char name; int yes, took_back; };
static struct event past[1000];
static int npast;
static uint64_t afresh_at[8];            /* by source: when its last lock ends */
#define QUIET (15 * 60 * S)

static int in_a_row(uint64_t source, char name, uint64_t now, uint64_t *delay_end) {
    int n = 0;
    uint64_t end = 0;
    for (int i = 0; i < npast; i++) {
        const struct event *e = &past[i];
        if (e->source != source || e->name != name) continue;
        if (now >= afresh_at[source] && e->at < afresh_at[source]) continue;
        if (e->yes || (n && e->at >= end + QUIET)) n = 0;
        if (e->yes) continue;
        n++;
        end = e->delay_end;              /* in a row, the last is the latest */
    }
    *delay_end = end;
    return n && now < end + QUIET ? n : 0;
}
static int of_source(uint64_t source, uint64_t now, uint64_t *lock_end) {
    int n = 0;
    uint64_t end = 0;
    *lock_end = 0;
    for (int i = 0; i <= npast; i++) {
        const struct event *e = &past[i];
        uint64_t at = i < npast ? e->at : now;
        if (i < npast && e->source != source) continue;
        if (*lock_end ? at >= *lock_end : at >= end + QUIET) n = 0, *lock_end = 0;
        if (i == npast) break;
        if (e->yes) { n = n > e->took_back ? n - e->took_back : 0; continue; }
        if (e->delay_end > end) end = e->delay_end;
        if (++n == 100) *lock_end = e->at + QUIET;
    }
    return n;
}
static void model(void) {
    static struct auth_try p[40], q[8];
    static const uint64_t delay[] = { 1, 2, 4, 8, 16, 30 };
    int seen[3] = { 0 };
    for (int round = 0; round < 80; round++) {
        CHECK(auth_throttle_init(&H, p, N(p), q, N(q)) == AUTH_OK);
        npast = 0;
        memset(afresh_at, 0, sizeof afresh_at);
        uint64_t now = 0;
        while (npast < (int)N(past)) {
            uint64_t s = rnd(round % 4 ? 3 : 1), end, lock;
            char n[2] = { (char)('a' + rnd(4)), 0 };
            now += rnd(round % 4 ? 20 : 300) == 0 ? rnd(1000) * S : rnd(round % 3 ? 40 : 2) * S;
            int k = in_a_row(s, n[0], now, &end);
            of_source(s, now, &lock);
            enum auth_gate want = lock ? AUTH_LOCKED : k && now < end ? AUTH_WAIT : AUTH_GO;
            uint64_t left = lock ? lock - now : want == AUTH_WAIT ? end - now : 0;
            CHECK(ask(s, n, now) == want && wait_ns == left);
            seen[want]++;
            if (want != AUTH_GO) { if (rnd(3)) now += left; continue; }
            struct event e = { s, now, 0, n[0], rnd(round % 4 == 2 ? 6 : 100) == 0, k };
            e.delay_end = now + delay[k > 5 ? 5 : k] * S;
            past[npast++] = e;
            tell(s, n, now, e.yes);
            of_source(s, now, &lock);
            if (lock) afresh_at[s] = lock;
        }
    }
    CHECK(seen[AUTH_WAIT] > 1000 && seen[AUTH_LOCKED] > 100);
}

int main(void) {
    policy();
    login();
    same_cost();
    delays();
    locks();
    full_tables();
    afresh();
    ending();
    model();
    CHECK_DONE("test_auth_login");
}
