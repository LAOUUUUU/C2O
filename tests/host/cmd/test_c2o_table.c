/* Host tests of /bin/c2o's own table (user/c2o/table.c): every command can
 * be found, helps, and its examples are commands that would run. Our own
 * code. */
#include "cmd_test.h"
#include "../../../user/c2o/table.c"

static const struct cmd *ran;
static struct cmd_run how;
#define RUN(f) int f(struct cmd_run *r) { ran = r->c; how = *r; return 0; }
RUN(run_all) RUN(run_help) RUN(run_version) RUN(run_net) RUN(run_ping) RUN(run_connect) RUN(run_listen) RUN(run_disk)
RUN(run_mount) RUN(run_unmount) RUN(run_sync) RUN(run_packs) RUN(run_install) RUN(run_remove)
static const char *old_ran;
#define OLD(f, name) int f(struct cmd_run *r, int argc, char **argv) { (void)argv; ran = r->c; old_ran = name; return argc; }
OLD(old_netinfo, "netinfo") OLD(old_ping, "ping") OLD(old_nc, "nc") OLD(old_df, "df") OLD(old_mount, "mount")
OLD(old_umount, "umount") OLD(old_sync, "sync") OLD(old_hub, "hub")

static int go(const char *line) {
    static char buf[300];
    char *argv[20];
    int argc = 0;
    snprintf(buf, sizeof buf, "%s", line);
    for (char *t = strtok(buf, " "); t; t = strtok(0, " ")) argv[argc++] = t;
    argv[argc] = 0;
    t_clear();
    ran = 0;
    old_ran = 0;
    return cmd_main(&c2o_table, &t_out, argc, argv);
}

/* Fits a terminal: 80 columns, one screen, plain text, nothing at a line's end. */
static void fits(const char *s, const char *what) {
    int rows = 0;
    CHECK(t_plain(s, strlen(s), 1));
    while (*s) {
        const char *e = strchr(s, '\n');
        CHECK(e != 0);
        if (!e) break;
        if (e - s > 80 || (e > s && e[-1] == ' ')) {
            CHECK(!"a line that is too long, or ends with a blank");
            fprintf(stderr, "  %s: %.*s\n", what, (int)(e - s), s);
        }
        rows++;
        s = e + 1;
    }
    CHECK(rows <= 24);
    if (rows > 24) fprintf(stderr, "  %s: %d lines\n", what, rows);
}

int main(void) {
    const struct cmd *t = c2o_table.cmd;
    CHECK(!*t[0].words && c2o_table.n > 10);
    for (int i = 0; i < c2o_table.n; i++) {
        const struct cmd *c = &t[i];
        char line[200];
        CHECK(c->run && c->args && *c->summary && c->min <= c->max && c->flags <= CMD_FLAGS);
        CHECK(!c->min == (!*c->args || *c->args == '['));
        CHECK(!c->run_old || c->old);
        CHECK(!c->old == !c->old_args);
        /* its parents are commands, too, or it couldn't be found step by step */
        for (const char *p = c->words; (p = strchr(p, ' ')); p++) {
            snprintf(line, sizeof line, "%.*s", (int)(p - c->words), c->words);
            int up = 0;
            for (int k = 0; k < c2o_table.n; k++) up |= !strcmp(t[k].words, line);
            CHECK(up);
        }
        for (int k = 0; k < i; k++) CHECK(strcmp(t[k].words, c->words) != 0);
        for (int a = 0; a < c->flags; a++) {
            const struct cmd_flag *f = &c->flag[a];
            CHECK(*f->name && *f->help && f->min <= f->max && f->letter != 'h' && f->letter != 'j' && f->letter != 'y');
            CHECK(!f->value || f->max);
            for (int b = 0; b < a; b++) CHECK(strcmp(f->name, c->flag[b].name) && f->letter != c->flag[b].letter);
        }
        if (!i) continue;
        /* Its help, asked for in every way. */
        static char page[4096];
        snprintf(line, sizeof line, "c2o %s --help", c->words);
        CHECK(go(line) == 0 && !ran && !got[2][0]);
        snprintf(page, sizeof page, "%s", got[1]);
        fits(page, c->words);
        CHECK(strstr(page, c->summary) != 0);
        if (c->run_old) {
            snprintf(line, sizeof line, "%.*s --help", (int)strcspn(c->old, " "), c->old);
            CHECK(go(line) == 0 && !ran);
            CHECK(!strncmp(got[1], c->old, strcspn(c->old, " ")) && !strstr(got[1], "--"));      /* none of c2o's flags */
            CHECK(strstr(got[1], c->old_args) != 0);
            fits(got[1], c->old);
        }
        CHECK(c->example[0] != 0);
        for (int e = 0; e < 3 && c->example[e]; e++) {
            CHECK(go(c->example[e]) == 0 && ran == c);
            if (ran != c) fprintf(stderr, "  %s\n", c->example[e]);
        }
    }
    struct cmd_run r = { .o = &t_out, .t = &c2o_table, .c = t };
    t_clear();
    cmd_list(&r);
    fits(t_text(), "the list");
    t_clear();
    cmd_exit_codes(&r);
    fits(t_text(), "the exit codes");

    /* The links the archive has are the short names the table knows. */
    static const char names[] = CMD_SHORT;
    int links = 0, short_names = 0;
    for (const char *p = names; *p; links++) {
        char n[20];
        size_t l = strcspn(p, " ");
        snprintf(n, sizeof n, "%.*s", (int)l, p);
        CHECK(go(n) == 1 && old_ran && !strcmp(old_ran, n));
        p += l;
        while (*p == ' ') p++;
    }
    for (int i = 0; i < c2o_table.n; i++) short_names += t[i].run_old != 0;
    CHECK(links == short_names && links == 8);

    /* What changes things asks for it by its whole name. */
    CHECK(go("c2o packs remove a b") == 2 && !ran);
    CHECK(go("c2o packs remov a") == 2 && !ran);
    CHECK(strstr(got[2], "Did you mean: c2o packs remove?") != 0);
    CHECK(go("c2o unmount /data") == 2 && !ran && strstr(got[2], "Did you mean: c2o disk unmount?"));
    CHECK(go("c2o disk umount /data") == 2 && !ran && strstr(got[2], "Did you mean: c2o disk unmount?"));
    CHECK(go("c2o net ping --count 0 10.0.2.2") == 2 && !ran);
    CHECK(go("c2o net ping -s 0 -i 0 10.0.2.2") == 0 && how.given == 6 && how.val[1] == 0);
    CHECK_DONE("c2o table");
}
