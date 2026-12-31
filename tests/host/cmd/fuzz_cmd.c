/* c2o-cmd under random input: text and streams of any bytes, and command
 * lines made of real words, damaged ones and noise. A terminal must never
 * get anything it could obey, JSON must always be JSON, and what a command
 * is given must keep to its table. Our own code. */
#include "cmd_test.h"

static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static size_t rnd(size_t n) { return (size_t)(next() % n); }

/* Bytes near what matters: escapes, UTF-8 beginnings and middles, borders. */
static size_t noise(char *b, size_t most) {
    static const char *const bit[] = { "\x1b[", "\r\n", "\r", "\n", "\t", "\xe2\x80\xae", "\xc2\x9b", "\xe2\x82\xac", "\xf0\x9f\x98\x80",
                                       "\xef\xbb\xbf", "\xed\xa0\x80", "\xf4\x90", "\xe2\x80", "\xf3\xa0\x81\x81", "\xc2\xad", "\xe3\x85\xa4", "\\", "\"", "a", "bc", "--", "/" };
    size_t n = 0, want = rnd(most + 1);
    while (n < want) {
        if (rnd(3)) {
            const char *s = bit[rnd(sizeof bit / sizeof bit[0])];
            size_t l = strlen(s);
            if (rnd(8) == 0 && l > 1) l = 1 + rnd(l - 1);
            if (n + l > want) break;
            memcpy(b + n, s, l);
            n += l;
        } else {
            b[n++] = (char)next();
        }
    }
    return n;
}

static long shown_marks, kept;
static void texts(int rounds) {
    static char whole[1 << 14];
    char raw[200];
    for (int i = 0; i < rounds && !check_failures; i++) {
        size_t n = noise(raw, sizeof raw);
        /* A stream in random pieces is the stream in one piece. */
        for (int pieces = 0; pieces < 2; pieces++) {
            struct cmd_clean c = { { 0 }, 0 };
            t_clear();
            for (size_t at = 0; at < n;) {
                size_t k = pieces ? 1 + rnd(n - at < 9 ? n - at : 9) : n;
                char *p = malloc(k);                     /* exact: ASan sees one byte too many */
                memcpy(p, raw + at, k);
                cmd_clean_more(&c, &t_out, p, k);
                free(p);
                CHECK(c.n <= 3);
                at += k;
            }
            cmd_clean_end(&c, &t_out);
            CHECK(t_plain(t_text(), got_n[1], 1));
            if (!pieces) memcpy(whole, got[1], got_n[1] + 1);
            else CHECK_STR(got[1], whole);
        }
        /* A string: clean, as wide as said, and the same to JSON. */
        for (size_t k = 0; k < n; k++) if (!raw[k]) raw[k] = 'z';
        char *s = malloc(n + 1);
        memcpy(s, raw, n);
        s[n] = 0;
        t_clear();
        cmd_text(&t_out, s);
        CHECK(t_plain(t_text(), got_n[1], 0));
        size_t wide = 0;
        for (size_t k = 0; k < got_n[1]; k++) wide += ((unsigned char)got[1][k] & 0xc0) != 0x80;
        CHECK(cmd_width(s) == wide);
        if (t_plain(s, n, 0)) {                          /* nothing wrong with it: nothing changed */
            CHECK_STR(got[1], s);
            kept++;
        } else {
            CHECK(strcmp(got[1], s) != 0);
            shown_marks++;
        }
        struct cmd_json j;
        t_clear();
        cmd_json_start(&j, &t_out, s);
        cmd_json_str(&j, s, s);
        cmd_json_end(&j);
        CHECK(t_plain(t_text(), got_n[1], 1) && t_json_line(got[1]));
        free(s);
    }
}

static long ran, short_ran;
static int run(struct cmd_run *r) {
    ran++;
    CHECK(r->argc >= r->c->min && r->argc <= r->c->max && !r->old);
    CHECK(!r->json || (r->c->opts & CMD_JSON));
    CHECK(!r->yes || (r->c->opts & CMD_ASKS));
    CHECK(!(r->given >> r->c->flags));
    for (int k = 0; k < r->c->flags; k++)
        if ((r->given & 1u << k) && r->c->flag[k].value) CHECK(r->val[k] >= r->c->flag[k].min && r->val[k] <= r->c->flag[k].max);
    size_t sum = 0;
    for (int i = 0; i < r->argc; i++) sum += strlen(r->argv[i]);      /* all there to read */
    CHECK(sum < 10000);
    if (r->c->opts & CMD_ASKS) { int no = cmd_confirm(r, "Remove ", r->argv[0]); if (no) return no; }
    return rnd(2) ? cmd_fail_sys(r, CMD_NET, -(long)rnd(60), r->argc ? r->argv[0] : "", CMD_END) : 0;
}
static int run_old(struct cmd_run *r, int argc, char **argv) {
    short_ran++;
    CHECK(r->old && argc >= 1 && argv[0]);
    return 0;
}
static const struct cmd_flag fl[] = {
    { "count", "N", "how many", 1, 1000, 'c' }, { "size", "BYTES", "how big", 0, ~0ull, 's' }, { "all", 0, "everything", 0, 0, 0 } };
static const struct cmd cmds[] = {
    { "", "", "what there is", 0, 0, 0, 0, 0, 0, { 0 }, 0, 0, run, 0 },
    { "net", "", "the network", 0, fl + 2, 1, 0, 0, CMD_JSON, { 0 }, "netinfo", "", run, run_old },
    { "net ping", "HOST", "asks", 0, fl, 3, 1, 1, 0, { 0 }, "ping", "HOST", run, run_old },
    { "disk", "[/DIR...]", "sizes", 0, 0, 0, 0, 255, CMD_JSON | CMD_PATHS, { 0 }, 0, 0, run, 0 },
    { "disk erase", "NAME", "gone", 0, 0, 0, 1, 1, CMD_ASKS | CMD_JSON, { 0 }, 0, 0, run, 0 },
};
static const struct cmd_table tab = { "c2o", "", cmds, sizeof cmds / sizeof cmds[0] };

static long said[6];
static void lines(int rounds) {
    static const char *const word[] = { "c2o", "net", "ping", "disk", "erase", "--json", "-j", "--help", "-h", "--yes", "-y", "--",
                                        "--count", "-c", "--count=5", "--size", "-s", "--all", "/data", "10.0.2.2", "3", "1000",
                                        "18446744073709551615", "-", "", "netinfo" };
    for (int i = 0; i < rounds && !check_failures; i++) {
        int argc = (int)rnd(9);
        char *argv[9], *made[9];
        for (int k = 0; k < argc; k++) {
            char b[100];
            size_t n;
            if (rnd(6)) {
                const char *w = k == 0 && rnd(4) ? "c2o" : word[rnd(sizeof word / sizeof word[0])];
                n = strlen(w);
                memcpy(b, w, n);
                if (n && rnd(5) == 0) b[rnd(n)] = (char)next();
                if (n && rnd(9) == 0) n--;
            } else {
                n = noise(b, 60);
            }
            for (size_t c = 0; c < n; c++) if (!b[c]) b[c] = '1';
            argv[k] = made[k] = malloc(n + 1);
            memcpy(made[k], b, n);
            made[k][n] = 0;
        }
        argv[argc] = 0;
        person = rnd(2) != 0;
        typed = rnd(2) ? "y\n" : "nothing that is a yes";
        t_clear();
        int e = cmd_main(&tab, &t_out, argc, argv);
        CHECK(e >= 0 && e <= 5);
        if (e >= 0 && e <= 5) said[e]++;
        CHECK(t_plain(got[1], got_n[1], 1) && t_plain(got[2], got_n[2], 1));
        if (got_n[2]) {                                  /* one line, and never on success */
            const char *said_at = got[2];                /* perhaps behind a question */
            for (const char *q; (q = strstr(said_at, " [y/N] ")); ) said_at = q + 7;
            CHECK(!*said_at || (e != 0 && strchr(said_at, '\n') == got[2] + got_n[2] - 1));
            CHECK(!*said_at || !strncmp(said_at, "c2o", 3) || t_json_line(said_at) || !strcmp(said_at, "Nothing was changed.\n"));
        }
        CHECK(e == 0 || got_n[2]);
        CHECK(t_out.used == 0 && t_out.fd == 1);
        for (int k = 0; k < argc; k++) free(made[k]);
    }
}

int main(void) {
    texts(150000);
    CHECK(kept > 1000 && shown_marks > 10000);
    lines(300000);
    CHECK(ran > 10000 && short_ran > 1000 && said[1] > 100 && said[2] > 10000 && said[3] > 10 && said[4] > 10 && said[5] > 10);
    printf("cmd fuzz: %ld texts kept, %ld marked; %ld commands ran, %ld short names, %ld mistakes\n", kept, shown_marks, ran, short_ran, said[2]);
    CHECK_DONE("cmd fuzz");
}
