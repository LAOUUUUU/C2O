/* The user database: the one spelling, every rule about names and ids, and
 * what damage does: it never grants anything and is never silent. */
#include "db_test.h"

static struct auth_user U[8];
static struct auth_db D;
static char T[20000];
static size_t TN;              /* what parse_sealed read, in T */

static int parse(const char *s, size_t n) {
    char *e = exact(s, n);
    memset(&D, 0xAA, sizeof D);
    int r = auth_db_parse(&D, U, N(U), e, n);
    drop(e, n);
    CHECK(D.n <= N(U));
    CHECK((r == AUTH_EDAMAGED) == (D.bad_lines || D.bad_end));
    CHECK((r == AUTH_OK || r == AUTH_EDAMAGED) == !D.unread);
    if (D.unread) {
        /* never written back as an empty database, not even when told to go on */
        char buf[200];
        size_t len;
        for (int told = 0; told < 2; told++) {
            CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
            CHECK(auth_db_write(&D, AUTH_DB_PUBLIC, buf, sizeof buf, &len) == AUTH_EINVAL);
            auth_db_drop_damage(&D);
        }
        CHECK(D.max_uid == 0 && D.next == 0);
    }
    CHECK((D.first_bad != 0) == (D.bad_lines != 0));
    if (r != AUTH_OK && r != AUTH_EDAMAGED) CHECK(D.n == 0);
    return r;
}
static int parse_sealed(const char *s) { TN = seal(s, strlen(s), T, sizeof T); return parse(T, TN); }

/* One line between a good header and end: accepted? */
static int one(const char *line) {
    char s[9000];
    snprintf(s, sizeof s, "c2o-users 1 full\n%s\nend\n", line);
    int r = parse_sealed(s);
    CHECK(r == AUTH_OK ? D.n == 1 : (r == AUTH_EDAMAGED && D.n == 0 && D.bad_lines == 1 && D.first_bad == 2 && !D.bad_end));
    return r == AUTH_OK;
}

/* Sums made with Python's hashlib, so the format is fixed here. */
#include "golden_users.h"

static void golden(void) {
    char buf[4000];
    size_t len = 0, n = sizeof golden_full - 1;
    CHECK(parse(golden_full, n) == AUTH_OK);
    CHECK(D.n == 3 && D.kind == AUTH_DB_FULL);
    if (D.n != 3) return;
    CHECK_STR(U[0].name, "netd"); CHECK(U[0].uid == 5 && U[0].gid == 5 && !U[0].has_hash && !U[0].ngroups);
    CHECK_STR(U[0].home, "/"); CHECK_STR(U[0].display, "");
    CHECK_STR(U[1].name, "anna"); CHECK_STR(U[1].display, "Anna Example"); CHECK_STR(U[1].home, "/home/anna");
    CHECK_STR(U[1].shell, "/bin/sh");
    CHECK(U[1].uid == 1000 && U[1].gid == 1000 && U[1].has_hash && U[1].hash.cost.m == 8);
    CHECK_STR(U[2].display, "B\xC3\xB6"); CHECK(U[2].ngroups == 2 && U[2].groups[0] == 20 && U[2].groups[1] == 1000);
    CHECK(auth_in_group(&U[1], AUTH_GID_ADMIN) && !auth_in_group(&U[2], AUTH_GID_ADMIN));
    CHECK(D.next == 1005);
    CHECK(!U[0].disabled && !U[1].disabled && U[2].disabled == 1 && D.max_uid == 1001);
    CHECK(auth_in_group(&U[2], 1000) && auth_in_group(&U[2], 1001) && !auth_in_group(&U[2], 21));
    CHECK(auth_db_by_name(&D, "anna", 4) == &U[1] && auth_db_by_name(&D, "ann", 3) == NULL);
    CHECK(auth_db_by_name(&D, "annab", 5) == NULL && auth_db_by_name(&D, "", 0) == NULL);
    CHECK(auth_db_by_name(&D, "netd", 4) == &U[0] && auth_db_by_name(&D, "bo-2_x", 6) == &U[2]);
    CHECK(auth_db_by_uid(&D, 1001) == &U[2] && auth_db_by_uid(&D, 5) == &U[0]);
    CHECK(auth_db_by_uid(&D, 0) == NULL && auth_db_by_uid(&D, 1002) == NULL);

    CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(len == n && !memcmp(buf, golden_full, n));
    for (size_t cap = 0; cap < n; cap += 1 + cap / 40) {
        char *small = exact(buf, cap);
        CHECK(auth_db_write(&D, AUTH_DB_FULL, small, cap, &len) == AUTH_ESPACE);
        drop(small, cap);
    }
    char *full = exact(buf, n);
    CHECK(auth_db_write(&D, AUTH_DB_FULL, full, n, &len) == AUTH_OK && len == n);
    drop(full, n);

    /* the public copy: the same people, nothing about passwords */
    CHECK(auth_db_write(&D, AUTH_DB_PUBLIC, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(len == sizeof golden_public - 1 && !memcmp(buf, golden_public, len));
    CHECK(parse(buf, len) == AUTH_OK && D.n == 3 && D.kind == AUTH_DB_PUBLIC);
    CHECK(!U[1].has_hash && all_zero(&U[1].hash, sizeof U[1].hash));
    CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);   /* would lose every password */
    CHECK(auth_db_write(&D, AUTH_DB_PUBLIC, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(auth_db_write(&D, 2, buf, sizeof buf, &len) == AUTH_EINVAL);
}

static void names_and_ids(void) {
    static const char *const good[] = { T_NETD, T_ANNA, T_BO,
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=abcdefghijklmnopqrstuvwxyz012345 uid=2147483646 gid=2147483646 groups=1,2,3,2147483645 display=%25%20= home=/a/..b/.c shell=/a disabled=no hash=!",
        "user name=rooty uid=999 gid=999 groups=998 display=x home=/x shell=/x disabled=no hash=!",
        "user name=a uid=60000 gid=60000 groups= display= home=/%C3%A9%20x shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32 display= home=/a shell=/a disabled=no hash=!",
    };
    for (size_t i = 0; i < N(good); i++) {
        CHECK(one(good[i]));
        char buf[3000];
        size_t len;
        CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);
        CHECK(len == TN && !memcmp(buf, T, len));
    }
    static const char *const bad[] = {
        /* names */
        "user name= uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=Anna uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=1a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=-a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a.b uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a/b uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a%20b uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=\xC3\xA9 uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=abcdefghijklmnopqrstuvwxyz0123456 uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=root uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=admin uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=system uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=nobody uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        /* ids */
        "user name=a uid=0 gid=0 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=0 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=0 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=10 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1001 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=01000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=4294968296 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=2147483647 gid=2147483647 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=4294967295 gid=4294967295 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=65534 gid=65534 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=65535 gid=65535 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=10 gid=10 groups= display= home=/a shell=/a disabled=no hash=!",      /* its group would be admin */
        "user name=a uid=-1 gid=-1 groups= display= home=/a shell=/a disabled=no hash=!",
        /* groups */
        "user name=a uid=1000 gid=1000 groups=0 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=10,10 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=20,10 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=1000 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=10, display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=,10 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=65535 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33 display= home=/a shell=/a disabled=no hash=!",
        "user name=svc uid=5 gid=5 groups=10 display= home=/a shell=/a disabled=no hash=!",      /* a service is never an admin */
        "user name=svc uid=5 gid=5 groups= display= home=/a shell=/a disabled=no hash=" T_PHC,   /* nor has it a password */
        "user name=svc uid=999 gid=999 groups=10 display= home=/a shell=/a disabled=no hash=!",
        "user name=svc uid=999 gid=999 groups= display= home=/a shell=/a disabled=no hash=" T_PHC,
        /* display names */
        "user name=a uid=1000 gid=1000 groups= display=%00 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%0A home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%1B[2J home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%7F home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%C2%85 home=/a shell=/a disabled=no hash=!",      /* U+0085 */
        "user name=a uid=1000 gid=1000 groups= display=%E2%80%AE home=/a shell=/a disabled=no hash=!",   /* U+202E */
        "user name=a uid=1000 gid=1000 groups= display=%E2%81%A6 home=/a shell=/a disabled=no hash=!",   /* U+2066 */
        "user name=a uid=1000 gid=1000 groups= display=%E2%80%A8 home=/a shell=/a disabled=no hash=!",   /* U+2028 */
        "user name=a uid=1000 gid=1000 groups= display=%E2%80%8F home=/a shell=/a disabled=no hash=!",   /* U+200F */
        "user name=a uid=1000 gid=1000 groups= display=%C3 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%C0%80 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%ED%A0%80 home=/a shell=/a disabled=no hash=!",
        /* paths */
        "user name=a uid=1000 gid=1000 groups= display= home= shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell= disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a/ shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=//a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a//b shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a/../b shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a/.. shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/. shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a/./b shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a%00b shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a%0Ab shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=sh disabled=no hash=!",
        /* disabled */
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled= hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=1 hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no%20 hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=yess hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no",
        /* spelling */
        "user name=a uid=1000 gid=1000 groups= display=%41 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%c3%b6 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=% home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=%2 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=\xC3\xB6 home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=a\tb home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display=a b home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000  gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user uid=1000 name=a gid=1000 groups= display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 display= home=/a shell=/a disabled=no hash=!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=! x=1",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!!",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no",
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!\r",
        "User name=a uid=1000 gid=1000 groups= display= home=/a shell=/a hash=!",
        "", " ", "#", "user", "end x", "enduser",
        /* a cost that would exhaust the machine */
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=$argon2id$v=19$m=4194304,t=1,p=1" T_SALT T_HASH,
        "user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=$argon2id$v=19$m=8,t=4000000,p=1" T_SALT T_HASH,
    };
    for (size_t i = 0; i < N(bad); i++)
        if (one(bad[i])) { CHECK(!"accepted a bad line"); fprintf(stderr, "  %s\n", bad[i]); }

    /* the longest values, and one more */
    char line[6000], v[400];
    for (int over = 0; over < 2; over++) {
        memset(v, 'd', sizeof v);
        v[AUTH_DISPLAY_MAX + over] = 0;
        snprintf(line, sizeof line, "user name=a uid=1000 gid=1000 groups= display=%s home=/a shell=/a disabled=no hash=!", v);
        CHECK(one(line) == !over);
        memset(v, 'd', sizeof v);
        v[0] = '/';
        v[AUTH_PATH_MAX + over] = 0;
        snprintf(line, sizeof line, "user name=a uid=1000 gid=1000 groups= display= home=%s shell=/a disabled=no hash=!", v);
        CHECK(one(line) == !over);
        snprintf(line, sizeof line, "user name=a uid=1000 gid=1000 groups= display= home=/a shell=%s disabled=no hash=!", v);
        CHECK(one(line) == !over);
    }
    /* the longest line there can be is as short as promised */
    struct auth_user big = { .name = "abcdefghijklmnopqrstuvwxyz012345", .uid = AUTH_UID_MAX, .gid = AUTH_UID_MAX,
                             .ngroups = 32, .has_hash = 1 };
    for (uint32_t i = 0; i < 32; i++) big.groups[i] = AUTH_UID_MAX - 40 + i;
    memset(big.display, ' ', AUTH_DISPLAY_MAX);
    memset(big.home, ' ', AUTH_PATH_MAX); big.home[0] = '/';
    memset(big.shell, ' ', AUTH_PATH_MAX); big.shell[0] = '/';
    big.hash = (struct auth_phc){ .cost = { 131072, 4, 16 }, .saltlen = 48, .hashlen = 64 };
    struct auth_db db;
    size_t len;
    auth_db_new(&db, &big, 1);
    db.n = 1;
    db.next = AUTH_UID_NONE_LEFT;
    CHECK(auth_db_write(&db, AUTH_DB_FULL, T, sizeof T, &len) == AUTH_OK);
    CHECK(len < AUTH_DB_LINE_MAX);
    CHECK(parse(T, len) == AUTH_OK && D.n == 1 && !memcmp(&U[0], &big, sizeof big));
}

static void headers(void) {
    static const char *const bad[] = { "", "\n", "c2o-users 1 full", "c2o-users 2 full\nend\n", "c2o-users 1\nend\n",
        "c2o-users 1 fuller\nend\n", "c2o-users 1 full \nend\n", " c2o-users 1 full\nend\n", "end\n",
        T_ANNA "\nend\n", "\nc2o-users 1 full\nend\n", "c2o-users 1 full\r\nend\n" };
    for (size_t i = 0; i < N(bad); i++) {
        CHECK(parse(bad[i], strlen(bad[i])) == AUTH_EFORMAT);
        CHECK(parse_sealed(bad[i]) == (i == 2 ? AUTH_EDAMAGED : AUTH_EFORMAT));   /* seal ends the line */
    }
    CHECK(parse_sealed("c2o-users 1 full\nend\n") == AUTH_OK && D.n == 0);
    CHECK(parse_sealed("c2o-users 1 public\nend\n") == AUTH_OK && D.kind == AUTH_DB_PUBLIC);
    /* a public line in a full file and the other way round */
    CHECK(parse_sealed("c2o-users 1 public\n" T_ANNA "\nend\n") == AUTH_EDAMAGED && D.n == 0);
    CHECK(parse_sealed("c2o-users 1 public\nuser name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no\nend\n") == AUTH_OK);
    /* more users than the caller has room for: none, not the first few */
    size_t n = sizeof golden_full - 1;
    char *e = exact(golden_full, n);
    size_t len;
    CHECK(auth_db_parse(&D, U, 2, e, n) == AUTH_ESPACE && D.n == 0 && all_zero(U, 2 * sizeof U[0]));
    CHECK(D.unread && !D.bad_lines && !D.bad_end);             /* not damage */
    auth_db_drop_damage(&D);
    CHECK(auth_db_write(&D, AUTH_DB_FULL, T, sizeof T, &len) == AUTH_EINVAL);
    CHECK(auth_db_parse(&D, U, 3, e, n) == AUTH_OK && D.n == 3);
    drop(e, n);
}

/* The users in D are all, byte for byte, users of the undamaged file. */
static struct auth_user good_users[8];
static uint32_t ngood;
static uint32_t same_as_good(void) {
    uint32_t found = 0;
    for (uint32_t i = 0; i < D.n; i++) {
        uint32_t j = 0;
        while (j < ngood && memcmp(&U[i], &good_users[j], sizeof U[i])) j++;
        CHECK(j < ngood);
        found += j < ngood;
    }
    return found;
}

static void damage(void) {
    size_t n = sizeof golden_full - 1;
    CHECK(parse(golden_full, n) == AUTH_OK);
    ngood = D.n;
    size_t end_line = find_in(golden_full, n, "\nend ") + 1;
    memcpy(good_users, U, sizeof U);
    char *m = malloc(2 * n);
    /* every bit of every byte, and a byte lost or added everywhere */
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < 10; k++) {
            size_t len = n;
            memcpy(m, golden_full, n);
            if (k < 8) m[i] ^= (char)(1 << k);
            else if (k == 8) { memmove(m + i, m + i + 1, n - i - 1); len--; }
            else { memmove(m + i + 1, m + i, n - i); len++; }   /* doubles byte i */
            int r = parse(m, len);
            CHECK(r == AUTH_EDAMAGED || r == AUTH_EFORMAT);
            if (r == AUTH_EFORMAT) { CHECK(i <= 16); continue; }   /* only in the first line */
            CHECK(same_as_good() == D.n);
            CHECK(D.n >= ngood - 2);              /* one bad byte costs at most the two lines it joins */
            CHECK(D.n == ngood || D.bad_lines);   /* a lost user shows as a refused line */
            /* the whole-file sum always notices; a newline after the end is a line too many */
            CHECK(D.bad_end || (i == n - 1 && k == 9 && D.first_bad == 6));
            /* the next uid is the right one or none: none when its own line is
             * hit, or when a damaged line seems to have a higher uid */
            int hit = i == n - 1 ? k < 8 : i >= end_line || (i == end_line - 1 && k != 9);
            CHECK(D.next == (hit || D.max_uid >= 1005 ? 0 : 1005));
            char w[3000];
            size_t wn;
            uint32_t next = D.next;
            auth_db_drop_damage(&D);
            CHECK(auth_db_write(&D, AUTH_DB_FULL, w, sizeof w, &wn) == (next ? AUTH_OK : AUTH_EDAMAGED));
        }
    /* every truncation */
    for (size_t i = 0; i < n; i++) {
        int r = parse(golden_full, i);
        CHECK(r == (i < 17 ? AUTH_EFORMAT : AUTH_EDAMAGED));
        CHECK(same_as_good() == D.n);
        if (i >= 17) CHECK(D.bad_end);
    }
    free(m);
    /* whole lines lost, repeated, moved or added after the end */
    char s[6000];
    size_t at[8], lines = 0;
    at[lines++] = 0;
    for (size_t i = 0; i < n; i++) if (golden_full[i] == '\n') at[lines++] = i + 1;
    CHECK(lines == 6);
    for (size_t drop_line = 1; drop_line < 5; drop_line++) {
        size_t a = at[drop_line], b = at[drop_line + 1];
        memcpy(s, golden_full, a);
        memcpy(s + a, golden_full + b, n - b);
        CHECK(parse(s, n - (b - a)) == AUTH_EDAMAGED && D.bad_end);
        CHECK(D.n == (drop_line == 4 ? 3 : 2));
        memcpy(s, golden_full, b);                       /* the line twice */
        memcpy(s + b, golden_full + a, n - a);
        CHECK(parse(s, n + (b - a)) == AUTH_EDAMAGED);
        CHECK(D.n == (drop_line == 4 ? 3 : 2));          /* a user twice: neither counts */
        CHECK(D.bad_lines == (drop_line == 4 ? 1 : 2));
        CHECK(D.first_bad == (drop_line == 4 ? 6 : drop_line + 1));
    }
    size_t a = at[2], b = at[3];                         /* anna after the end */
    memcpy(s, golden_full, n);
    memcpy(s + n, golden_full + a, b - a);
    CHECK(parse(s, n + (b - a)) == AUTH_EDAMAGED && D.n == 3 && D.bad_lines == 1 && D.first_bad == 6);
    memcpy(s, golden_full, a);
    memcpy(s + a, golden_full + b, n - b);
    memcpy(s + n - (b - a), golden_full + a, b - a);
    CHECK(parse(s, n) == AUTH_EDAMAGED && D.next == 1005);
    CHECK(parse(s, n) == AUTH_EDAMAGED && D.n == 2 && auth_db_by_name(&D, "anna", 4) == NULL);

    /* a damaged database isn't written until the caller says so */
    size_t len;
    CHECK(auth_db_write(&D, AUTH_DB_FULL, s, sizeof s, &len) == AUTH_EDAMAGED);
    CHECK(auth_db_write(&D, AUTH_DB_PUBLIC, s, sizeof s, &len) == AUTH_EDAMAGED);
    auth_db_drop_damage(&D);
    CHECK(auth_db_write(&D, AUTH_DB_FULL, s, sizeof s, &len) == AUTH_OK);
    CHECK(parse(s, len) == AUTH_OK && D.n == 2);
    CHECK(parse(golden_full, n - 1) == AUTH_EDAMAGED && D.bad_end && !D.bad_lines);   /* only the last newline */
    CHECK(auth_db_write(&D, AUTH_DB_FULL, s, sizeof s, &len) == AUTH_EDAMAGED);
}

#define U_(name, uid) "user name=" name " uid=" uid " gid=" uid " groups=10 display= home=/a shell=/a disabled=no hash=!\n"
static void doubles(void) {
    /* the same id or name twice: nobody can tell who is right */
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") U_("b", "1000") U_("c", "1002") "end\n") == AUTH_EDAMAGED);
    CHECK(D.n == 1 && D.bad_lines == 2 && D.first_bad == 2 && !D.bad_end);
    CHECK_STR(U[0].name, "c");
    CHECK(auth_db_by_uid(&D, 1000) == NULL && auth_db_by_name(&D, "a", 1) == NULL);
    CHECK(parse_sealed("c2o-users 1 full\n" U_("c", "1002") U_("a", "1000") U_("a", "1001") "end\n") == AUTH_EDAMAGED);
    CHECK(D.n == 1 && D.bad_lines == 2 && D.first_bad == 3);
    /* a chain: a-b share an id, b-c a name; all three go */
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") U_("b", "1000") U_("b", "1001") U_("d", "1003") "end\n") == AUTH_EDAMAGED);
    CHECK(D.n == 1 && D.bad_lines == 3);
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") U_("a", "1001") U_("a", "1002") "end\n") == AUTH_EDAMAGED);
    CHECK(D.n == 0 && D.bad_lines == 3);
    /* first_bad is the lowest line, whichever check found it */
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") U_("b", "1000") "junk\nend\n") == AUTH_EDAMAGED);
    CHECK(D.bad_lines == 3 && D.first_bad == 2);
}

static void writer(void) {
    struct auth_user u[2];
    struct auth_db db;
    auth_db_new(&db, u, 2);
    db.n = 1;
    db.next = 1002;
    char buf[3000];
    size_t len;
    memset(u, 0, sizeof u);
    CHECK(one("user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=" T_PHC));
    struct auth_user good = U[0];
#define TRY(want, change) do { u[0] = good; change; CHECK(auth_user_ok(&u[0]) == ((want) == AUTH_OK)); \
    CHECK(auth_db_write(&db, AUTH_DB_FULL, buf, sizeof buf, &len) == (want)); } while (0)
    TRY(AUTH_OK, (void)0);
    TRY(AUTH_EINVAL, u[0].uid = 0);
    TRY(AUTH_EINVAL, u[0].gid = 10);
    TRY(AUTH_EINVAL, u[0].name[0] = 'A');
    TRY(AUTH_EINVAL, memset(u[0].name, 'a', sizeof u[0].name));         /* no final 0 */
    TRY(AUTH_EINVAL, memset(u[0].display, 'a', sizeof u[0].display));
    TRY(AUTH_EINVAL, memset(u[0].home, '/', sizeof u[0].home));
    TRY(AUTH_EINVAL, (memset(u[0].home, 'a', sizeof u[0].home), u[0].home[0] = '/'));
    TRY(AUTH_EINVAL, (memset(u[0].shell, 'a', sizeof u[0].shell), u[0].shell[0] = '/'));
    TRY(AUTH_EINVAL, u[0].ngroups = 33);
    TRY(AUTH_EINVAL, u[0].ngroups = 1);                                 /* group 0 */
    TRY(AUTH_OK, (u[0].ngroups = 1, u[0].groups[0] = AUTH_GID_ADMIN));
    TRY(AUTH_EINVAL, u[0].hash.saltlen = 7);
    TRY(AUTH_EINVAL, u[0].hash.hashlen = 65);
    TRY(AUTH_EINVAL, u[0].hash.cost.m = AUTH_M_MAX + 1);
    TRY(AUTH_EINVAL, u[0].hash.cost.t = 0);
    TRY(AUTH_OK, (u[0].has_hash = 0, u[0].hash.cost.t = 0));
    TRY(AUTH_OK, u[0].disabled = 1);
    TRY(AUTH_EINVAL, u[0].disabled = 2);
    TRY(AUTH_EINVAL, memcpy(u[0].display, "a\n", 3));
    /* two users the reader would refuse */
    db.n = 2;
    u[0] = u[1] = good;
    CHECK(auth_db_write(&db, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    u[1].uid = u[1].gid = 1001;
    CHECK(auth_db_write(&db, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    u[1].name[0] = 'b';
    CHECK(auth_db_write(&db, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(parse(buf, len) == AUTH_OK && D.n == 2);
    u[1].uid = u[1].gid = 1000;
    CHECK(auth_db_write(&db, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    CHECK(auth_name_ok("anna", 4) && !auth_name_ok("root", 4) && !auth_name_ok("anna", 0));
}

/* Characters that nobody sees or that turn the text around, from Unicode
 * 18.0.0: Bidi_Control, Default_Ignorable_Code_Point, and general category
 * Cc, Zl, Zp and Cf. Left in: the Cf that are visible (number and end
 * signs), and what names need: the zero width joiner and non-joiner
 * (Persian, Indic, emoji) and variation selectors. */
static const uint32_t hidden[][2] = {
    { 0, 0x1F }, { 0x7F, 0x9F }, { 0xAD, 0xAD }, { 0x34F, 0x34F }, { 0x61C, 0x61C }, { 0x115F, 0x1160 }, { 0x17B4, 0x17B5 },
    { 0x180E, 0x180E }, { 0x200B, 0x200B }, { 0x200E, 0x200F }, { 0x2028, 0x202E }, { 0x2060, 0x206F }, { 0x3164, 0x3164 },
    { 0xFEFF, 0xFEFF }, { 0xFFA0, 0xFFA0 }, { 0xFFF0, 0xFFFB }, { 0x13430, 0x1343F }, { 0x1BCA0, 0x1BCA3 }, { 0x1D173, 0x1D17A },
    { 0xE0000, 0xE00FF }, { 0xE01F0, 0xE0FFF } };
static void characters(void) {
    CHECK(one("user name=a uid=1000 gid=1000 groups= display= home=/a shell=/a disabled=no hash=!"));
    struct auth_user u = U[0];
    for (uint32_t c = 1; c <= 0x10FFFF; c++) {
        int bad = c >= 0xD800 && c <= 0xDFFF;
        for (size_t i = 0; i < N(hidden); i++) bad |= c >= hidden[i][0] && c <= hidden[i][1];
        char *d = u.display;
        memset(d, 0, 8);
        if (c < 0x80) d[0] = (char)c;
        else if (c < 0x800) { d[0] = (char)(0xC0 | c >> 6); d[1] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { d[0] = (char)(0xE0 | c >> 12); d[1] = (char)(0x80 | (c >> 6 & 63)); d[2] = (char)(0x80 | (c & 63)); }
        else { d[0] = (char)(0xF0 | c >> 18); d[1] = (char)(0x80 | (c >> 12 & 63)); d[2] = (char)(0x80 | (c >> 6 & 63)); d[3] = (char)(0x80 | (c & 63)); }
        if (auth_user_ok(&u) == bad) { CHECK(!"wrong answer for a character"); fprintf(stderr, "  U+%04X\n", c); }
    }
}

static void highest_uid(void) {
    CHECK(parse_sealed("c2o-users 1 full\nend\n") == AUTH_OK && D.max_uid == 0);
    /* a refused line's uid still counts, wherever the damage is */
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") U_("Bad", "1007") U_("c", "1002") "end\n") == AUTH_EDAMAGED);
    CHECK(D.n == 2 && D.max_uid == 1007);
    auth_db_drop_damage(&D);
    CHECK(D.max_uid == 1007);
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1009") U_("a", "1008") "end\n") == AUTH_EDAMAGED && D.n == 0 && D.max_uid == 1009);
    CHECK(parse_sealed("c2o-users 1 full\nuser name=x uid=1003 giduser name=y uid=1020 g\nend\n") == AUTH_EDAMAGED && D.max_uid == 1020);
    CHECK(parse_sealed("c2o-users 1 full\nuid=1004\nuid=10x5\nuid=\nuid=2147483647\nuid=99999999999999999999\nui=1100\nend\n") == AUTH_EDAMAGED);
    CHECK(D.max_uid == 1004);
    /* a name that looks like one doesn't, or it could use up every uid */
    CHECK(parse_sealed("c2o-users 1 full\nuser name=x uid=1003 gid=1003 display=uid=2147483646 homf=\nend\n") == AUTH_EDAMAGED);
    CHECK(D.max_uid == 1003);
    /* and after the end */
    TN = seal("c2o-users 1 full\nend\n", 21, T, sizeof T);
    memcpy(T + TN, "uid=1040\n", 9);
    CHECK(parse(T, TN + 9) == AUTH_EDAMAGED && !D.bad_end && D.max_uid == 1040);
}

/* ---- the next uid ---- */
#define END_(next) "end next=" next "\n"
static struct auth_user person(const char *name) {
    struct auth_user u;
    memset(&u, 0, sizeof u);
    snprintf(u.name, sizeof u.name, "%s", name);
    snprintf(u.home, sizeof u.home, "/home/%s", name);
    snprintf(u.shell, sizeof u.shell, "/bin/sh");
    return u;
}
static void next_uid(void) {
    char buf[3000];
    size_t len;
    uint32_t uid;
    struct auth_user p = person("dan");
    /* what a file may say */
    static const struct { const char *next; int good; } said[] = { { "1003", 1 }, { "1002", 0 }, { "1001", 0 }, { "1000", 0 }, { "999", 0 },
        { "0", 0 }, { "", 0 }, { "01003", 0 }, { "65534", 0 }, { "65535", 0 }, { "65536", 1 }, { "2147483646", 1 }, { "2147483647", 1 },
        { "2147483648", 0 }, { "4294968299", 0 }, { "1003x", 0 }, { "1003 x=1", 0 } };
    for (size_t i = 0; i < N(said); i++) {
        snprintf(buf, sizeof buf, "c2o-users 1 full\n%send next=%s\n", U_("a", "1000") U_("b", "1002"), said[i].next);
        int r = parse_sealed(buf);
        CHECK(r == (said[i].good ? AUTH_OK : AUTH_EDAMAGED) && D.n == 2);   /* the users stay either way */
        CHECK((D.next != 0) == said[i].good);
        if (said[i].good) CHECK(D.next == strtoul(said[i].next, NULL, 10));
        else {
            auth_db_drop_damage(&D);
            CHECK(auth_db_add(&D, &p, &uid) == AUTH_EDAMAGED && D.n == 2);
            CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EDAMAGED);
            CHECK(auth_db_by_name(&D, "a", 1) == &U[0]);
        }
    }
    CHECK(parse_sealed("c2o-users 1 full\n" END_("999")) == AUTH_EDAMAGED && parse_sealed("c2o-users 1 full\n" END_("1000")) == AUTH_OK);
    /* something after the file sum, with a right line sum */
    size_t end = seal("c2o-users 1 full\nend\n", 21, T, sizeof T) - 22, start = 17;
    memcpy(T + end, " x=1 sum=", 5);
    sum16(T + start, end + 4 - start, buf);
    TN = end + 4 + (size_t)snprintf(T + end + 4, 30, " sum=%s\n", buf);
    CHECK(parse(T, TN) == AUTH_EDAMAGED && D.next == 0 && D.bad_lines == 1);
    /* a refused line with a higher uid puts it in doubt; a lower one doesn't */
    CHECK(parse_sealed("c2o-users 1 full\n" U_("Bad", "1007") END_("1007")) == AUTH_EDAMAGED && D.next == 0);
    CHECK(parse_sealed("c2o-users 1 full\n" U_("Bad", "1007") END_("1008")) == AUTH_EDAMAGED && D.next == 1008);
    /* not while lines are refused; after they are dropped, above them */
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_EDAMAGED && D.n == 0);
    auth_db_drop_damage(&D);
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == 1008 && D.next == 1009);

    /* a new database, people coming and going */
    struct auth_db db;
    auth_db_new(&db, U, 3);
    CHECK(db.next == 1000 && db.n == 0);
    p.uid = p.gid = 7;                                          /* not the caller's to choose */
    CHECK(auth_db_add(&db, &p, &uid) == AUTH_OK && uid == 1000 && db.n == 1 && U[0].uid == 1000 && U[0].gid == 1000);
    CHECK(auth_db_add(&db, &p, &uid) == AUTH_EINVAL && db.next == 1001 && db.n == 1);      /* the name is taken */
    p = person("Eva");
    CHECK(auth_db_add(&db, &p, &uid) == AUTH_EINVAL && db.next == 1001);
    p = person("eva");
    CHECK(auth_db_add(&db, &p, &uid) == AUTH_OK && uid == 1001);
    CHECK(auth_db_remove(&db, 1001) == AUTH_OK && db.n == 1 && db.next == 1002 && all_zero(&U[1], sizeof U[1]));
    CHECK(auth_db_remove(&db, 1001) == AUTH_EINVAL);
    CHECK(auth_db_write(&db, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(parse(buf, len) == AUTH_OK && D.next == 1002);
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == 1002);  /* eva again is somebody else */
    CHECK(auth_db_remove(&D, 1000) == AUTH_OK && D.n == 1 && U[0].uid == 1002);
    /* never lower than it was read or given, whoever changes it */
    D.next = 1003; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(auth_db_remove(&D, 1002) == AUTH_OK);
    D.next = 1002; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    D.next = 1004; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);
    CHECK(parse(buf, len) == AUTH_OK && D.next == 1004);
    D.next = 1003; CHECK(auth_db_write(&D, AUTH_DB_PUBLIC, buf, sizeof buf, &len) == AUTH_EINVAL);
    D.next = 0; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EDAMAGED);
    D.next = 65535; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    D.next = AUTH_UID_NONE_LEFT + 1; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    /* and above every user, also ones the caller put in */
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") END_("1002")) == AUTH_OK);
    U[0].uid = U[0].gid = 1002; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL);
    U[0].uid = U[0].gid = 1001; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK);

    /* no room in the array; nothing is used up */
    CHECK(parse(golden_full, sizeof golden_full - 1) == AUTH_OK);
    D.cap = 3;
    p = person("dan");
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_ESPACE && D.next == 1005 && D.n == 3);
    CHECK(parse(golden_public, sizeof golden_public - 1) == AUTH_OK);
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_EINVAL);            /* only the full one */
    /* over the two numbers nobody can have */
    CHECK(parse_sealed("c2o-users 1 full\n" END_("65533")) == AUTH_OK);
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == 65533 && D.next == 65536);
    p = person("eva");
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == 65536 && D.next == 65537);
    /* the last one, then none, also after writing and reading */
    CHECK(parse_sealed("c2o-users 1 full\n" END_("2147483646")) == AUTH_OK);
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == AUTH_UID_MAX && D.next == AUTH_UID_NONE_LEFT);
    p = person("dan");
    uid = 5;
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_ELIMIT && uid == 5 && D.n == 1);
    CHECK(auth_db_remove(&D, AUTH_UID_MAX) == AUTH_OK);
    CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK && parse(buf, len) == AUTH_OK);
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_ELIMIT && D.next == AUTH_UID_NONE_LEFT);

    /* repair: only what isn't known, only above everybody */
    CHECK(auth_db_repair_next(&D, AUTH_UID_NONE_LEFT) == AUTH_EINVAL);
    CHECK(parse_sealed("c2o-users 1 full\n" U_("a", "1000") U_("b", "1005") U_("Bad", "1009") "end next=\n") == AUTH_EDAMAGED);
    CHECK(D.n == 2 && D.next == 0 && D.max_uid == 1009);
    CHECK(auth_db_repair_next(&D, 1010) == AUTH_EDAMAGED);      /* first say what happens to the refused lines */
    auth_db_drop_damage(&D);
    static const uint32_t no[] = { 0, 999, 1000, 1005, 1009, 65534, 65535, AUTH_UID_NONE_LEFT + 1, UINT32_MAX };
    for (size_t i = 0; i < N(no); i++) CHECK(auth_db_repair_next(&D, no[i]) == AUTH_EINVAL && D.next == 0);
    CHECK(auth_db_repair_next(&D, 1010) == AUTH_OK && D.next == 1010);
    CHECK(auth_db_repair_next(&D, 1011) == AUTH_EINVAL && D.next == 1010);
    D.next = 1009; CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_EINVAL); D.next = 1010;
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == 1010);
    CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK && parse(buf, len) == AUTH_OK && D.n == 3 && D.next == 1011);
    /* raise: a known one, after going back to an older file */
    CHECK(auth_db_raise_next(&D, 1010) == AUTH_EINVAL && auth_db_raise_next(&D, 65535) == AUTH_EINVAL && D.next == 1011);
    CHECK(auth_db_raise_next(&D, 1011) == AUTH_OK && auth_db_raise_next(&D, 5000) == AUTH_OK && D.next == 5000);
    p = person("eve");
    CHECK(auth_db_add(&D, &p, &uid) == AUTH_OK && uid == 5000);
    CHECK(auth_db_write(&D, AUTH_DB_FULL, buf, sizeof buf, &len) == AUTH_OK && parse(buf, len) == AUTH_OK && D.next == 5001);
    D.next = 0; CHECK(auth_db_raise_next(&D, 6000) == AUTH_EINVAL && D.next == 0);    /* that is a repair */
    CHECK(parse("", 0) == AUTH_EFORMAT && auth_db_raise_next(&D, 6000) == AUTH_EINVAL);
    CHECK(auth_db_repair_next(&D, 1010) == AUTH_EINVAL && auth_db_add(&D, &p, &uid) == AUTH_EINVAL && auth_db_remove(&D, 1000) == AUTH_EINVAL);
}

/* Random coming and going, saving, damage and repair, against a list of
 * every uid that was ever given. */
static void uids_model(void) {
    static uint32_t given[4000];
    static char file[12000], bad[12000];
    size_t len, flen = 0;
    int repairs = 0;
    for (int round = 0; round < 40; round++) {
        struct auth_db db;
        uint32_t ngiven = 0, highest = 999, serial = 0;
        auth_db_new(&db, U, N(U));
        CHECK(auth_db_write(&db, AUTH_DB_FULL, file, sizeof file, &flen) == AUTH_OK);
        for (int i = 0; i < 300; i++) {
            char name[12];
            uint32_t uid = 0;
            switch (rnd(6)) {
            case 0: case 1: case 2: {
                snprintf(name, sizeof name, "u%u", serial++);
                struct auth_user p = person(name);
                int r = auth_db_add(&db, &p, &uid);
                CHECK(r == (db.n == N(U) && !uid ? AUTH_ESPACE : AUTH_OK));
                if (r) break;
                for (uint32_t k = 0; k < ngiven; k++) CHECK(given[k] != uid);
                CHECK(uid > highest);
                given[ngiven++] = highest = uid;
                break;
            }
            case 3: if (db.n) CHECK(auth_db_remove(&db, U[rnd(db.n)].uid) == AUTH_OK); break;
            case 4:
                CHECK(auth_db_write(&db, AUTH_DB_FULL, file, sizeof file, &flen) == AUTH_OK);
                CHECK(auth_db_parse(&db, U, N(U), file, flen) == AUTH_OK);
                break;
            default: {                                          /* one bad byte in the saved file */
                CHECK(auth_db_write(&db, AUTH_DB_FULL, file, sizeof file, &flen) == AUTH_OK);
                memcpy(bad, file, flen);
                bad[17 + rnd((uint32_t)flen - 17)] ^= (char)(1 << rnd(7));
                CHECK(auth_db_parse(&db, U, N(U), bad, flen) == AUTH_EDAMAGED);
                auth_db_drop_damage(&db);
                if (!db.next) { CHECK(auth_db_repair_next(&db, highest + 1 > db.max_uid ? highest + 1 : db.max_uid + 1) == AUTH_OK); repairs++; }
                highest = db.next - 1;
                break;
            }
            }
            CHECK(db.next > highest);
        }
        CHECK(auth_db_write(&db, AUTH_DB_FULL, file, sizeof file, &len) == AUTH_OK);
    }
    CHECK(repairs > 100);
}

static void admins(void) {
    struct auth_db none;
    auth_db_new(&none, U, N(U));
    CHECK(!auth_db_has_admin(&none));
    CHECK(one(T_ANNA) && auth_db_has_admin(&D));
    U[0].disabled = 1; CHECK(!auth_db_has_admin(&D)); U[0].disabled = 0;
    U[0].has_hash = 0; CHECK(!auth_db_has_admin(&D)); U[0].has_hash = 1;
    U[0].groups[0] = 11; CHECK(!auth_db_has_admin(&D));
    CHECK(one(T_BO) && !auth_db_has_admin(&D));
    CHECK(parse_sealed("c2o-users 1 full\n" T_NETD "\n" T_BO "\n" T_ANNA "\nend\n") == AUTH_OK && auth_db_has_admin(&D));
    D.unread = 1; CHECK(!auth_db_has_admin(&D));
}

int main(void) {
    characters();
    highest_uid();
    next_uid();
    uids_model();
    admins();
    golden();
    names_and_ids();
    headers();
    damage();
    doubles();
    writer();
    CHECK_DONE("test_auth_db");
}
