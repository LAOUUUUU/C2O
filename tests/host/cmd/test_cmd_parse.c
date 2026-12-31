/* Host tests of c2o-cmd's parser, help and errors, over a small table of
 * our own. Our own code. */
#include "cmd_test.h"
#include "c2o_abi.h"

static struct cmd_run seen;                    /* the last command that ran */
static char words_seen[256];
static int runs, old_runs, old_argc;

static int note(struct cmd_run *r) {
    runs++;
    seen = *r;
    words_seen[0] = 0;
    for (int i = 0; i < r->argc; i++) {
        strcat(words_seen, r->argv[i]);
        strcat(words_seen, "|");
    }
    return 0;
}
static int note_old(struct cmd_run *r, int argc, char **argv) {
    (void)argv;
    old_runs++;
    old_argc = argc;
    seen = *r;
    return 7;
}
static int erase(struct cmd_run *r) {
    int no = cmd_confirm(r, "Remove the thing ", r->argv[0]);
    if (no) return no;
    return note(r);
}
static int refused(struct cmd_run *r) { return cmd_fail_sys(r, CMD_DISK, C2O_EPRIV, r->argv[0], CMD_END); }

static const struct cmd_flag f_ping[] = {
    { "count", "N", "how many", 1, 1000, 'c' },
    { "size", "BYTES", "how big", 0, 65000, 's' },
    { "all", 0, "everything", 0, 0, 'a' },
};
static const struct cmd cmds[] = {
    { "", "", "what there is", 0, 0, 0, 0, 0, 0, { "x" }, 0, 0, note, 0 },
    { "net", "", "the network", "More about it.\n", 0, 0, 0, 0, CMD_JSON, { "x net" }, "netinfo", "[-a]", note, note_old },
    { "net ping", "HOST", "asks a host", 0, f_ping, 3, 1, 1, 0, { "x net ping 10.0.2.2", "x net ping -c 1 10.0.2.2" }, "ping", "HOST", note, note_old },
    { "net listen", "PORT", "waits", 0, 0, 0, 1, 1, 0, { "x net listen 80" }, "nc", "-l PORT", note, 0 },
    { "disk", "[/DIR...]", "sizes", 0, 0, 0, 0, 255, CMD_JSON | CMD_PATHS, { "x disk" }, 0, 0, note, 0 },
    { "disk erase", "NAME", "gone for good", 0, 0, 0, 1, 1, CMD_ASKS, { "x disk erase a" }, 0, 0, erase, 0 },
    { "version", "", "which system", 0, 0, 0, 0, 0, CMD_JSON, { "x version" }, 0, 0, note, 0 },
    { "disk mount", "DEVICE DIR", "shows it", 0, 0, 0, 2, 2, 0, { "x disk mount a b" }, 0, 0, refused, 0 },
};
static const struct cmd_table tab = { "x", "X: a test.", cmds, sizeof cmds / sizeof cmds[0] };

static int go(const char *line) {              /* words by spaces; "_" is an empty word */
    static char buf[1024];
    char *argv[64];
    int argc = 0;
    snprintf(buf, sizeof buf, "%s", line);
    for (char *t = strtok(buf, " "); t; t = strtok(0, " ")) argv[argc++] = strcmp(t, "_") ? t : t + 1;
    argv[argc] = 0;
    t_clear();
    memset(&seen, 0, sizeof seen);
    words_seen[0] = 0;
    runs = old_runs = 0;
    int r = cmd_main(&tab, &t_out, argc, argv);
    CHECK(t_out.used == 0 && t_out.fd == 1);   /* all of it is out, and fd 1 is next */
    return r;
}
#define RAN(line, w, given_words) do { CHECK(go(line) == 0); CHECK(runs == 1 && seen.c && !strcmp(seen.c->words, w)); \
    CHECK_STR(words_seen, given_words); CHECK_STR(got[2], ""); } while (0)
#define SAYS(line, code, err) do { CHECK(go(line) == (code)); CHECK(runs == 0 && old_runs == 0); \
    CHECK_STR(got[2], err); CHECK_STR(got[1], ""); } while (0)

static void words(void) {
    RAN("x", "", "");
    RAN("/bin/x", "", "");
    RAN("x net", "net", "");
    RAN("x net ping 10.0.2.2", "net ping", "10.0.2.2|");
    RAN("x disk /data /x", "disk", "/data|/x|");
    RAN("x disk -- data", "disk", "data|");    /* after -- it is no mistyped word */
    RAN("other net", "net", "");               /* a name we don't know: the whole command */
    CHECK(cmd_find(&tab, 0, 0) == &cmds[0]);
    CHECK(cmd_find(&tab, 2, (char *[]){ "net", "ping" }) == &cmds[2]);
    CHECK(!cmd_find(&tab, 2, (char *[]){ "net", "pin" }));
    CHECK(!cmd_find(&tab, 3, (char *[]){ "net", "ping", "ping" }));
    CHECK(!cmd_find(&tab, 1, (char *[]){ "ping" }));
    CHECK(!cmd_find(&tab, 1, (char *[]){ "" }));
}

static void unknown(void) {
    SAYS("x nte", 2, "x: there is no 'nte'. Did you mean: x net? See all with: x help\n");
    SAYS("x dsik /data", 2, "x: there is no 'dsik'. Did you mean: x disk? See all with: x help\n");
    SAYS("x ping 10.0.2.2", 2, "x: there is no 'ping'. Did you mean: x net ping? See all with: x help\n");
    SAYS("x net pign 1", 2, "x net: there is no 'pign'. Did you mean: x net ping? See all with: x help net\n");
    SAYS("x net li", 2, "x net: there is no 'li'. Did you mean: x net listen? See all with: x help net\n");
    SAYS("x disk earse /a", 2, "x disk: there is no 'earse'. Did you mean: x disk erase? See all with: x help disk\n");
    SAYS("x disk data", 2, "x disk: there is no 'data'. See all with: x help disk\n");
    SAYS("x netinfo", 2, "x: there is no 'netinfo'. Did you mean: x net? See all with: x help\n");
    SAYS("x frobnicate", 2, "x: there is no 'frobnicate'. See all with: x help\n");
    SAYS("x \x1b[2Jnet", 2, "x: there is no '\\x1b[2Jnet'. See all with: x help\n");
    SAYS("x _", 2, "x: there is no ''. See all with: x help\n");
    SAYS("x q", 2, "x: there is no 'q'. See all with: x help\n");
    SAYS("x listeen 1", 2, "x: there is no 'listeen'. Did you mean: x net listen? See all with: x help\n");  /* one too many */
    SAYS("x net listn 1", 2, "x net: there is no 'listn'. Did you mean: x net listen? See all with: x help net\n");
    /* The same word in two places: the one that belongs here, though it is the later row. */
    static const struct cmd two[] = {
        { .words = "", .args = "", .run = note }, { .words = "a", .args = "", .run = note }, { .words = "a show", .args = "", .run = note },
        { .words = "b", .args = "", .run = note }, { .words = "b show", .args = "", .run = note } };
    static const struct cmd_table t2 = { "x", "", two, 5 };
    t_clear();
    CHECK(cmd_main(&t2, &t_out, 3, (char *[]){ "x", "b", "shwo", 0 }) == 2);
    CHECK_STR(got[2], "x b: there is no 'shwo'. Did you mean: x b show? See all with: x help b\n");
    /* Longer than anything the comparison has room for; and so long that a
     * count of differences in one byte would come round to a small one. */
    char many[260] = "x ";
    memset(many + 2, 'q', 257);
    CHECK(go(many) == 2 && !strstr(got[2], "Did you mean"));
    SAYS("x netnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnet", 2,
         "x: there is no 'netnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnetnet'. See all with: x help\n");
}

static void flags(void) {
    RAN("x net ping -c 3 h", "net ping", "h|");
    CHECK(seen.given == 1 && seen.val[0] == 3);
    RAN("x net ping h --count=1000 --size 0 -a", "net ping", "h|");
    CHECK(seen.given == 7 && seen.val[0] == 1000 && seen.val[1] == 0);
    RAN("x net ping --count 3 --count 4 h", "net ping", "h|");   /* the last one holds */
    CHECK(seen.val[0] == 4);
    RAN("x net ping -- -c", "net ping", "-c|");
    CHECK(seen.given == 0);
    RAN("x net --json", "net", "");
    CHECK(seen.json == 1);
    RAN("x disk -j /a", "disk", "/a|");
    CHECK(seen.json == 1);
    RAN("x net ping -", "net ping", "-|");
#define SEE " See: x net ping --help\n"
    SAYS("x net ping --cuont 3 h", 2, "x net ping: there is no flag '--cuont'." SEE);
    SAYS("x net ping --counts 3 h", 2, "x net ping: there is no flag '--counts'." SEE);
    SAYS("x net ping --coun 3 h", 2, "x net ping: there is no flag '--coun'." SEE);
    SAYS("x net ping -ca h", 2, "x net ping: there is no flag '-ca'." SEE);
    SAYS("x net ping --all=1 h", 2, "x net ping: --all takes no value." SEE);
    SAYS("x net ping --json h", 2, "x net ping: there is no flag '--json'." SEE);
    SAYS("x net ping --yes h", 2, "x net ping: there is no flag '--yes'." SEE);
    SAYS("x net ping --= h", 2, "x net ping: there is no flag '--='." SEE);
    SAYS("x net ping h --count", 2, "x net ping: --count needs N." SEE);
    SAYS("x net ping --count 0 h", 2, "x net ping: --count takes a number from 1 to 1000, not '0'." SEE);
    SAYS("x net ping --count= h", 2, "x net ping: --count takes a number from 1 to 1000, not ''." SEE);
    SAYS("x net ping -c 1001 h", 2, "x net ping: --count takes a number from 1 to 1000, not '1001'." SEE);
    SAYS("x net ping -c 3x h", 2, "x net ping: --count takes a number from 1 to 1000, not '3x'." SEE);
    SAYS("x net ping", 2, "x net ping: it needs HOST." SEE);
    SAYS("x net ping a b", 2, "x net ping: 'b' is one word too many." SEE);
    SAYS("x disk mount a", 2, "x disk mount: it needs DEVICE DIR. See: x disk mount --help\n");
    SAYS("x --json net", 2, "x: there is no flag '--json'. See: x --help\n");
    /* With --json the error is JSON as well, wherever the flag stands. */
    CHECK(go("x net pign --json") == 2);
    CHECK_STR(got[2], "{\"error\":{\"code\":\"usage\",\"message\":\"there is no 'pign'\","
                      "\"hint\":\"Did you mean: x net ping? See all with: x help net\"}}\n");
    CHECK(go("x net --json --bad\"\x1b") == 2);
    CHECK_STR(got[2], "{\"error\":{\"code\":\"usage\",\"message\":\"there is no flag '--bad\\\"\\u001b'\","
                      "\"hint\":\"See: x net --help\"}}\n");
    CHECK(t_json_line(got[2]));
    CHECK(go("x net -- --json") == 2 && got[2][0] == 'x');       /* a word, not the flag */
}

static void help(void) {
    static const char page[] = "x net ping [flags] HOST\n"
        "  asks a host\n\n"
        "Flags\n"
        "  -c, --count N     how many\n"
        "  -s, --size BYTES  how big\n"
        "  -a, --all         everything\n"
        "  -h, --help        this page\n"
        "      --version     which system\n\n"
        "Examples\n"
        "  x net ping 10.0.2.2\n"
        "  x net ping -c 1 10.0.2.2\n\n"
        "Short name: ping HOST\n";
    CHECK(go("x net ping --help") == 0 && runs == 0);
    CHECK_STR(got[1], page);
    CHECK(go("x net ping -h -c nonsense --what") == 0 && runs == 0);    /* it helps whatever else is wrong */
    CHECK_STR(got[1], page);
    /* A short name's help says what that name takes, not what c2o does. */
    CHECK(go("ping --help") == 0 && old_runs == 0);
    CHECK_STR(got[1], "ping HOST\n  asks a host\n\nMore than that: x help net ping\n");
    CHECK(go("x net ping -- --help") == 0 && runs == 1);
    CHECK(go("x net --help") == 0);
    CHECK_STR(got[1], "x net [flags]\n  the network\n\nMore about it.\n\nFlags\n"
                      "  -j, --json     the answer as JSON\n  -h, --help     this page\n      --version  which system\n\n"
                      "Examples\n  x net\n\n"
                      "Below it\n  x net ping HOST    asks a host\n  x net listen PORT  waits\n\n"
                      "Short name: netinfo [-a]\n");
    CHECK(go("x disk erase --help") == 0);
    CHECK(strstr(got[1], "  -y, --yes      don't ask first\n") != 0);
    CHECK(go("x --help") == 0 && runs == 1 && seen.c == &cmds[0]);      /* the same as x alone */
    SAYS("x nte --help", 2, "x: there is no 'nte'. Did you mean: x net? See all with: x help\n");
    CHECK(go("x net --json pign -h") == 0 && !got[2][0]);       /* help comes before what is wrong further on */
    struct cmd_run r = { .o = &t_out, .t = &tab, .c = &cmds[0] };
    t_clear();
    cmd_list(&r);
    CHECK_STR(t_text(), "  x net                    the network\n"
                        "  x net ping HOST          asks a host\n"
                        "  x net listen PORT        waits\n"
                        "  x disk [/DIR...]         sizes\n"
                        "  x disk erase NAME        gone for good\n"
                        "  x version                which system\n"
                        "  x disk mount DEVICE DIR  shows it\n");
    t_clear();
    cmd_exit_codes(&r);
    CHECK(strstr(t_text(), "0") && strstr(t_text(), "130"));
}

static void version(void) {
    CHECK(go("x --version") == 0 && runs == 1 && !strcmp(seen.c->words, "version") && !seen.json);
    CHECK(go("x net ping --version") == 0 && runs == 1 && !strcmp(seen.c->words, "version"));
    CHECK(go("x net ping -c x --version h") == 0 && runs == 1 && !strcmp(seen.c->words, "version") && !seen.argc);
    CHECK(go("x net --json --version") == 0 && runs == 1 && seen.json);
    CHECK(go("x net --version --help") == 0 && runs == 0 && strstr(got[1], "the network"));     /* help comes first */
    CHECK(go("x disk -- --version") == 0 && !strcmp(seen.c->words, "disk"));
    CHECK(go("ping --version") == 0 && runs == 1 && !old_runs && !strcmp(seen.c->words, "version") && !seen.old);
    CHECK(go("ping --version x") == 7);
}

/* What couldn't be written: 1 at the end, said on fd 2, and nothing more on fd 1. */
static void unwritten(void) {
    full = 1;
    t_out.failed = 0;
    CHECK(go("x net --help") == 1 && !got[1][0]);
    CHECK_STR(got[2], "x net: the answer couldn't be written. Is there room, and does what reads it still run?\n");
    t_out.failed = 0;
    CHECK(go("x net ping") == 2);               /* its own error stays */
    full = 0;
    t_out.failed = 0;
}

static void short_names(void) {
    CHECK(go("ping -c 1 h") == 7 && old_runs == 1 && old_argc == 4 && runs == 0);
    CHECK(seen.old && !strcmp(seen.old, "ping") && seen.c == &cmds[2]);
    CHECK(go("/bin/netinfo") == 7 && seen.old && !strcmp(seen.old, "netinfo") && old_argc == 1);
    CHECK(go("ping --help x") == 7);            /* only alone: the rest is its own business */
    CHECK(go("nc") == 0 && runs == 1 && !seen.old);     /* no run_old there: not a name of ours */
    CHECK(go("ping/ -c 1") == 2);               /* no name behind the slash */
    t_clear();
    CHECK(cmd_main(&tab, &t_out, 0, (char *[]){ 0 }) == 0 && runs == 1);
}

static void asking(void) {
    person = 1;
    static const struct { const char *typed; int go; } t[] = {
        { "y\n", 1 }, { "Y\n", 1 }, { "yes\n", 1 }, { "YES\nrest", 1 }, { "n\n", 0 }, { "\n", 0 }, { "", 0 }, { "y", 0 },
        { "yy\n", 0 }, { "yess\n", 0 }, { "no\nyes\n", 0 }, { " y\n", 0 }, { "ye\n", 0 },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        typed = t[i].typed;
        CHECK(go("x disk erase a\x1b") == !t[i].go && runs == t[i].go);
        CHECK_STR(got[1], "");                      /* a question is no answer: fd 1 is the answer's */
        CHECK_STR(got[2], t[i].go ? "Remove the thing 'a\\x1b'? This can't be undone. [y/N] "
                                  : "Remove the thing 'a\\x1b'? This can't be undone. [y/N] Nothing was changed.\n");
        CHECK(!strchr(t[i].typed, '\n') || strlen(typed) < strlen(t[i].typed));    /* the whole line was taken */
    }
    typed = "n\n";
    CHECK(go("x disk erase --yes a") == 0 && runs == 1);
    CHECK(go("x disk erase -y a") == 0 && runs == 1);
    CHECK_STR(typed, "n\n");
    person = 0;
    typed = "y\n";
    SAYS("x disk erase a", 2, "x disk erase: this can't be undone, and nobody is here to ask. To do it anyway, add --yes\n");
    CHECK_STR(typed, "y\n");
}

static void errors(void) {
    CHECK(go("x disk mount /dev/x /d") == 3);
    CHECK_STR(got[2], "x disk mount: /dev/x: only an administrator may. Ask an administrator of this machine to do it.\n");
    static const int codes[CMD_KINDS] = { 1, 2, 3, 4, 5 };
    for (int i = 0; i < CMD_KINDS; i++) CHECK(cmd_kinds[i].exit == codes[i] && cmd_kinds[i].code && cmd_kinds[i].text);
    struct cmd_run r = { .o = &t_out, .t = &tab, .c = &cmds[1] };
    t_clear();
    CHECK(cmd_fail(&r, CMD_NOT_FOUND, "Look elsewhere.", "one ", "two\n", CMD_END) == 4);
    CHECK_STR(got[2], "x net: one two\\x0a. Look elsewhere.\n");
    t_clear();                                  /* what was printed before stays before */
    cmd_put(&t_out, "half");
    CHECK(cmd_fail(&r, CMD_FAILED, "H", "w", CMD_END) == 1);
    CHECK_STR(got[1], "half");
    t_clear();
    CHECK(cmd_fail_sys(&r, CMD_NET, -999, "h", CMD_END) == 1);
    CHECK_STR(got[2], "x net: h: error -999. See: x net --help\n");
    t_clear();
    CHECK(cmd_fail_sys(&r, CMD_NET, C2O_EADDRINUSE, CMD_END) == 1);     /* no pieces */
    CHECK(!strncmp(got[2], "x net: address already in use. ", 31));
}

/* What the short names always said, copied from the programs they were
 * (user/nets.h, user/mounts.h and user/hub.c before decision 038 was built). */
static const char *net_said(int e) {
    switch (e) {
    case C2O_EADDRINUSE: return "address already in use";
    case C2O_EADDRNOTAVAIL: return "not an address of this machine";
    case C2O_ENETUNREACH: return "no route to that network";
    case C2O_EHOSTUNREACH: return "no route to that host, or it doesn't answer";
    case C2O_ECONNREFUSED: return "connection refused";
    case C2O_EDESTADDRREQ: return "no destination";
    case C2O_ENETDOWN: return "the network is down";
    case C2O_ENODEV: return "no such interface";
    case C2O_ENOTSOCK: return "not a socket";
    case C2O_EAFNOSUPPORT: return "address family not supported";
    case C2O_EPROTONOSUPPORT: return "protocol not supported";
    case C2O_ENOTCONN: return "not connected";
    case C2O_EPROTO: return "protocol error";
    case C2O_ETIMEDOUT: return "the other end doesn't answer";
    case C2O_ECONNRESET: return "connection reset by the other end";
    case C2O_EPIPE: return "the connection is closed";
    case C2O_EINPROGRESS: return "no answer in time";
    case C2O_EMSGSIZE: return "message too big";
    case C2O_EPRIV: return "only an administrator may";
    case C2O_EACCES: return "permission denied";
    case C2O_EAGAIN: return "try again (a limit, or nothing there)";
    case C2O_ENOMEM: return "out of memory";
    case C2O_EINVAL: return "invalid argument";
    case C2O_EINTR: return "interrupted";
    default: return 0;
    }
}
static const char *disk_said(int e) {
    switch (e) {
    case C2O_ENOENT: return "no such file or directory";
    case C2O_ENOTDIR: return "not a directory";
    case C2O_EBUSY: return "in use";
    case C2O_EINVAL: return "not a mount point, or not something that can be mounted";
    case C2O_EROFS: return "read-only";
    case C2O_EACCES: return "permission denied";
    case C2O_EPRIV: return "only an administrator may";
    case C2O_EIO: return "I/O error, or not a valid file system";
    case C2O_ENOMEM: return "out of memory";
    case C2O_ENOSPC: return "no room for another mount";
    default: return 0;
    }
}
static const char *pack_said(int e) {
    switch (e) {
    case C2O_ESIG: return "not signed by a key this system trusts";
    case C2O_EBADPACK: return "not a valid pack (or its module was refused)";
    case C2O_ESTALE: return "this pack or a newer one was installed before (no going back)";
    case C2O_EEXIST: return "already installed (remove it first)";
    case C2O_ENOENT: return "not found, or a pack it needs isn't installed";
    case C2O_EBUSY: return "in use (a program uses it, another pack needs it, or a module of that name is loaded)";
    case C2O_E2BIG: return "too big";
    case C2O_ENOMEM: case C2O_ENOSPC: return "out of memory";
    default: return 0;
    }
}
static void system_errors(void) {
    for (int e = -60; e < 0; e++) {
        const struct { enum cmd_area area; const char *said; } a[] = {
            { CMD_NET, net_said(e) }, { CMD_DISK, disk_said(e) }, { CMD_PACK, pack_said(e) } };
        for (int i = 0; i < 3; i++) {
            const struct cmd_sys *s = cmd_sys_find(a[i].area, e, 1);
            CHECK(!s == !a[i].said);
            if (s && a[i].said) CHECK_STR(s->text, a[i].said);
            s = cmd_sys_find(a[i].area, e, 0);          /* the new form knows at least as much */
            CHECK(s || !a[i].said);
            if (s) CHECK(s->e == e && s->text[0] && s->hint && s->hint[0]);
            if (s && e == C2O_EPRIV) CHECK(s->kind == CMD_DENIED);
        }
    }
}

int main(void) {
    words();
    unknown();
    flags();
    help();
    version();
    unwritten();
    short_names();
    asking();
    errors();
    system_errors();
    CHECK_DONE("cmd parse");
}
