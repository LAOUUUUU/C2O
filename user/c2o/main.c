/* /bin/c2o: one command for everything a person types to look at the system
 * or change it (decision 038). The first words choose a row of table.c; a
 * short name (ping, df, ...: links to this file) chooses it, too. It asks
 * for no right that who started it doesn't have. Our own code. */
#include "c2o.h"
#include "run.h"
#include "buildid.h"

static int out_write(int fd, const void *b, size_t n) {
    const char *p = b;
    while (n) {
        long r = sys_write(fd, p, n);
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}
static long in_read(int fd, void *b, size_t n) { return sys_read(fd, b, n); }
/* Only a terminal knows who is in front. No program has the number -1, so
 * asking changes nothing. */
int is_terminal(int fd) {
    int32_t nobody = -1;
    long r = sys_devctl(fd, C2O_DEVCTL_TTY_FOREGROUND, &nobody, sizeof nobody);
    return r == C2O_ESRCH || r == C2O_EBUSY;
}

int trouble(struct cmd_run *r, enum cmd_area area, const char *what, long e) {
    if (!r->old) return cmd_fail_sys(r, area, e, what, CMD_END);
    const struct cmd_sys *s = cmd_sys_find(area, e, 1);
    cmd_put(r->o, r->old);
    cmd_put(r->o, ": ");
    if (what) {
        cmd_text(r->o, what);
        cmd_put(r->o, ": ");
    }
    cmd_put(r->o, s ? s->text : "error");
    if (!s && area == CMD_PACK) {                          /* hub alone gave the number */
        cmd_put(r->o, " -");
        cmd_num(r->o, 0 - (uint64_t)e);
    }
    cmd_put(r->o, "\n");
    return 1;
}

int run_all(struct cmd_run *r) {
    cmd_put(r->o, r->t->about);
    cmd_put(r->o, "\n\n");
    cmd_list(r);
    cmd_put(r->o, "\nMore about one of them: c2o help net ping\n");
    return 0;
}

int run_help(struct cmd_run *r) {
    if (!r->argc) return run_all(r);
    if (r->argc == 1 && !strcmp(r->argv[0], "exit-codes")) {
        cmd_exit_codes(r);
        return 0;
    }
    int n = r->argc;
    const struct cmd *c;
    while (!(c = cmd_find(r->t, n, r->argv))) n--;         /* 0 words: always there */
    if (n < r->argc) return cmd_unknown(r, c, r->argv[n]);
    cmd_help(r, c);
    return 0;
}

int run_version(struct cmd_run *r) {
    if (r->json) {
        struct cmd_json j;
        cmd_json_start(&j, r->o, "c2o.version/1");
        cmd_json_str(&j, "system", "C2O");
        cmd_json_str(&j, "build", C2O_BUILD_ID);
        cmd_json_str(&j, "machine", "arm64");
        cmd_json_bool(&j, "development", C2O_DEV_KEYS);
        cmd_json_end(&j);
        return 0;
    }
    cmd_put(r->o, "C2O, build " C2O_BUILD_ID ", for arm64");
    cmd_put(r->o, C2O_DEV_KEYS ? " (a development build)\n" : "\n");
    return 0;
}

int main(int argc, char **argv) {
    static const struct cmd_io io = { out_write, in_read, is_terminal };
    static struct cmd_out o;                               /* filled in here: no .data, a page less in the file */
    o.io = &io;
    o.fd = 1;
    o.failed = 0;
    return cmd_main(&c2o_table, &o, argc, argv);
}
