/* c2o-cmd's parser: from argv to a command of the table with its flags and
 * words, or to a plain sentence about what is wrong. Our own code. */
#include "internal.h"

size_t cmd_word(const char *s, int i, const char **at) {
    for (;; s++) {
        size_t n = 0;
        while (s[n] && s[n] != ' ') n++;
        if (i-- == 0 || !s[n]) {
            *at = s;
            return i < 0 ? n : 0;
        }
        s += n;
    }
}
int cmd_words(const char *s) {
    int n = *s != 0;
    for (; *s; s++) n += *s == ' ';
    return n;
}

static int word_is(const char *s, int i, const char *w) {
    const char *p;
    size_t n = cmd_word(s, i, &p), k = 0;
    while (k < n && w[k] == p[k]) k++;
    return n && k == n && !w[n];
}

int cmd_below(const struct cmd *up, const struct cmd *c) {
    const char *a = up->words, *b = c->words;
    if (!*a) return *b != 0;
    while (*a && *a == *b) a++, b++;
    return !*a && *b == ' ';
}

const struct cmd *cmd_find(const struct cmd_table *t, int argc, char *const *argv) {
    for (int k = 0; k < t->n; k++) {
        int n = cmd_words(t->cmd[k].words), i = 0;
        while (i < n && i < argc && word_is(t->cmd[k].words, i, argv[i])) i++;
        if (i == n && n == argc) return &t->cmd[k];
    }
    return 0;
}

/* ---- a word that isn't there ---- */

#define NEAR_MAX 16

/* How many letters a and b[0..n) differ by: changed, missing, one too many,
 * or two that changed places. 99 when too long to compare. */
static int differ(const char *a, const char *b, size_t n) {
    size_t m = c_len(a);
    if (m > NEAR_MAX || n > NEAR_MAX) return 99;
    uint8_t row[3][NEAR_MAX + 1];
    for (size_t j = 0; j <= n; j++) row[0][j] = (uint8_t)j;
    for (size_t i = 1; i <= m; i++) {
        uint8_t *now = row[i % 3], *up = row[(i + 2) % 3], *up2 = row[(i + 1) % 3];
        now[0] = (uint8_t)i;
        for (size_t j = 1; j <= n; j++) {
            int v = up[j - 1] + (a[i - 1] != b[j - 1]);
            if (up[j] + 1 < v) v = up[j] + 1;
            if (now[j - 1] + 1 < v) v = now[j - 1] + 1;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && up2[j - 2] + 1 < v) v = up2[j - 2] + 1;
            now[j] = (uint8_t)v;
        }
    }
    return row[m % 3][n];
}

/* 0: the same word; up to 2: close; 99: another word. */
static int closeness(const char *typed, const char *w, size_t n) {
    size_t m = c_len(typed), k = 0;
    int d = differ(typed, w, n);
    if (d <= (m < 3 ? 0 : m < 5 ? 1 : 2)) return d;
    while (k < m && k < n && typed[k] == w[k]) k++;
    return m > 1 && k == m ? 1 : 99;                       /* the beginning of it */
}

int cmd_unknown(struct cmd_run *r, const struct cmd *under, const char *word) {
    const struct cmd *best = 0;
    int least = 99, level = cmd_words(under->words);
    for (int k = 0; k < r->t->n; k++) {
        const struct cmd *c = &r->t->cmd[k];
        const char *w;
        int here = cmd_below(under, c) && cmd_words(c->words) == level + 1;
        size_t n = cmd_word(c->words, cmd_words(c->words) - 1, &w);
        int d = *c->words ? closeness(word, w, n) : 99;
        if (c->old) {                                       /* or its short name */
            n = cmd_word(c->old, 0, &w);
            int e = closeness(word, w, n);
            if (e < d) d = e, here = 0;
        }
        if (d == 99) continue;
        d = 2 * d + !here;                                  /* what belongs here comes first */
        if (d < least) least = d, best = c;
    }
    char hint[160];
    size_t at = 0;
    const char *const part[] = { "Did you mean: ", r->t->name, " ", best ? best->words : "", "? ", "See all with: ",
                                 r->t->name, " help", *under->words ? " " : "", under->words };
    for (size_t i = best ? 0 : 5; i < sizeof part / sizeof part[0]; i++)
        for (const char *p = part[i]; *p && at < sizeof hint - 1; p++) hint[at++] = *p;
    hint[at] = 0;
    r->c = under;
    return cmd_fail(r, CMD_USAGE, hint, "there is no '", word, "'", CMD_END);
}

/* ---- flags ---- */

/* Does a, as typed, start with --name, and what is behind it? */
static const char *flag_rest(const char *a, const char *name) {
    if (a[0] != '-' || a[1] != '-') return 0;
    for (a += 2; *name && *a == *name; a++) name++;
    return !*name && (!*a || *a == '=') ? a : 0;
}
static int is_flag(const char *a, const char *name, char letter) {
    const char *rest = flag_rest(a, name);
    return (rest && !*rest) || (letter && a[0] == '-' && a[1] == letter && !a[2]);
}
static int has(int argc, char **argv, const char *name, char letter) {
    for (int i = 0; i < argc && !c_same(argv[i], "--"); i++)
        if (is_flag(argv[i], name, letter)) return 1;
    return 0;
}

/* One flag at argv[*i] (and its value, which may be the next word): 0, or
 * the exit code after saying what is wrong. */
static int one_flag(struct cmd_run *r, int argc, char **argv, int *i) {
    const struct cmd *c = r->c;
    const char *a = argv[*i];
    if (((c->opts & CMD_JSON) && is_flag(a, "json", 'j'))) return 0;        /* seen before */
    if ((c->opts & CMD_ASKS) && is_flag(a, "yes", 'y')) {
        r->yes = 1;
        return 0;
    }
    for (int k = 0; k < c->flags; k++) {
        const struct cmd_flag *f = &c->flag[k];
        const char *v = flag_rest(a, f->name);
        if (!v && !is_flag(a, f->name, f->letter)) continue;
        r->given |= 1u << k;
        if (!f->value) return v && *v ? cmd_fail(r, CMD_USAGE, 0, "--", f->name, " takes no value", CMD_END) : 0;
        if (v && *v) v++;
        else if (++*i < argc) v = argv[*i];
        else return cmd_fail(r, CMD_USAGE, 0, "--", f->name, " needs ", f->value, CMD_END);
        if (!cmd_number(v, f->max, &r->val[k]) && r->val[k] >= f->min) return 0;
        char lo[CMD_NUM], hi[CMD_NUM];
        return cmd_fail(r, CMD_USAGE, 0, "--", f->name, " takes a number from ", cmd_dec(lo, f->min), " to ",
                        cmd_dec(hi, f->max), ", not '", v, "'", CMD_END);
    }
    return cmd_fail(r, CMD_USAGE, 0, "there is no flag '", a, "'", CMD_END);
}

static int has_below(const struct cmd_table *t, const struct cmd *c) {
    for (int k = 0; k < t->n; k++)
        if (cmd_below(c, &t->cmd[k])) return 1;
    return 0;
}
/* Is a (not behind --) a mistyped word instead of something c takes? */
static int stray(struct cmd_run *r, const char *a) {
    if (!has_below(r->t, r->c)) return 0;
    if (!r->c->max) return 1;
    if (!(r->c->opts & CMD_PATHS)) return 0;
    while (*a && *a != '/') a++;
    return !*a;
}

/* Makes r the command "version", if there is one. */
static int version(struct cmd_run *r) {
    const struct cmd *c = cmd_find(r->t, 1, (char *[]){ "version" });
    if (c) r->c = c;
    return c != 0;
}

static int parse_and_run(struct cmd_run *r, int argc, char **argv) {
    /* The longest run of words that names a command. */
    int used = 0;
    r->c = &r->t->cmd[0];
    for (int n = 1; n <= argc; n++) {
        const struct cmd *c = cmd_find(r->t, n, argv);
        if (c) r->c = c, used = n;
    }
    argc -= used;
    argv += used;
    if ((r->c->opts & CMD_JSON) && has(argc, argv, "json", 'j')) r->json = 1;
    if (argc && argv[0][0] != '-' && stray(r, argv[0])) return cmd_unknown(r, r->c, argv[0]);
    if (has(argc, argv, "help", 'h')) {
        if (r->c == &r->t->cmd[0]) return r->c->run(r);
        cmd_help(r, r->c);
        return 0;
    }
    if (has(argc, argv, "version", 0) && version(r)) return r->c->run(r);
    int plain = 0;                                          /* behind -- */
    for (int i = 0; i < argc; i++) {
        char *a = argv[i];
        if (!plain && c_same(a, "--")) {
            plain = 1;
        } else if (!plain && a[0] == '-' && a[1]) {
            int e = one_flag(r, argc, argv, &i);
            if (e) return e;
        } else {
            if (!plain && stray(r, a)) return cmd_unknown(r, r->c, a);
            if (r->argc == r->c->max) return cmd_fail(r, CMD_USAGE, 0, "'", a, "' is one word too many", CMD_END);
            argv[r->argc++] = a;
        }
    }
    r->argv = argv;
    if (r->argc < r->c->min) return cmd_fail(r, CMD_USAGE, 0, "it needs ", r->c->args, CMD_END);
    return r->c->run(r);
}

int cmd_main(const struct cmd_table *t, struct cmd_out *o, int argc, char **argv) {
    struct cmd_run r = { .o = o, .t = t, .c = &t->cmd[0] };
    const char *as = argc > 0 ? argv[0] : "";
    for (const char *p = as; *p; p++)
        if (*p == '/') as = p + 1;
    int e = -1;
    for (int k = 0; k < t->n && e < 0; k++) {
        const struct cmd *c = &t->cmd[k];
        if (!c->run_old || !word_is(c->old, 0, as)) continue;
        r.c = c;
        if (argc == 2 && c_same(argv[1], "--help")) {
            cmd_help_old(&r, c);
            e = 0;
        } else if (argc == 2 && c_same(argv[1], "--version") && version(&r)) {
            e = r.c->run(&r);
        } else {
            r.old = as;
            e = c->run_old(&r, argc, argv);
        }
    }
    if (e < 0) e = parse_and_run(&r, argc > 0 ? argc - 1 : 0, argv + (argc > 0));
    cmd_to(o, 1);
    cmd_flush(o);
    if (o->failed && !e) {
        e = cmd_kinds[CMD_FAILED].exit;                     /* a short name only ends with it */
        if (!r.old) cmd_fail(&r, CMD_FAILED, "Is there room, and does what reads it still run?", "the answer couldn't be written", CMD_END);
    }
    return e;
}
