/* /bin/desk (G9): starts the window server and programs that use it, and ends
 * with them.
 *
 *   desk [-i] PROGRAM...     each PROGRAM is a name in /bin, or a path, with
 *                            its arguments: desk winhello "wintest hold"
 *                            -i: the programs may read desk's input (tests)
 *
 * desk is what stands between the system and the desktop: it opens the
 * screen (which takes the DEVICES privilege), hands it to the server and lets
 * go of it. The server runs as a service that may do nothing special but have
 * an urgent thread, the programs as an ordinary user with no privilege.
 *
 *   server     0 the lifeline   1, 2 the output   3 the way in   4 the screen
 *   programs   1, 2 the output   3 the way to the server, and C2O_WIN=3
 *
 * The output is desk's, but only to write: the console desk got is open for
 * reading too, and whoever has it reads what the user types.
 *
 * The way in is one channel (win_client.h). desk keeps both of its ends, so a
 * new server could take over the old one's (G9.9). The lifeline is a pipe only
 * desk can write to: when desk is gone, however that came, the server sees it
 * closed and ends, the programs lose their connection, and the console has the
 * screen again.
 *
 * The keyboard and pointer stay with the console until the server reads them
 * (G9.4), which also keeps Ctrl-C working there: it ends all of it. The server
 * ignores that signal and ends in order, by the lifeline.
 * init with a service list takes this job over later (B1). Our own code. */
#include "c2o.h"
#include "win_client.h"

#define NAME "desk"
#define SERVER_UID 20                          /* 1-999 are the system's services */
#define PERSON_UID 1000                        /* people: until there is a login (U2) */
#define END_MS 1000                            /* what is left after this long is killed */
#define MAX_PROGRAMS 16

static volatile long life = -1;                /* the lifeline's writing end */
static volatile int asked;                     /* to end */

/* A signal asks for the end: the server sees the lifeline close, and the rest
 * follows from its end. */
static void on_signal(int sig, struct c2o_siginfo *i, struct c2o_ucontext *uc) {
    (void)sig, (void)i, (void)uc;
    asked = 1;
    if (life >= 0) sys_close(life);
    life = -1;
}

static void let_go(void) {
    uint64_t all = C2O_SIGBIT(C2O_SIGINT) | C2O_SIGBIT(C2O_SIGTERM) | C2O_SIGBIT(C2O_SIGHUP);
    sys_sigmask(C2O_SIG_BLOCK, all, 0);         /* or a signal could close another descriptor */
    if (life >= 0) sys_close(life);
    life = -1;
    sys_sigmask(C2O_SIG_UNBLOCK, all, 0);
}

/* `line` (words with spaces between them) as uid with these privileges and
 * descriptors: its pid or an error. */
static long start(const char *line, uint32_t uid, uint64_t privs, const int32_t *map, unsigned nmap, const char *env) {
    char args[C2O_ARGS_MAX], path[C2O_ARGS_MAX + 5] = "/bin/";
    size_t n = 0;
    for (const char *s = line; *s; s++) {
        if (n == sizeof args - 1) return C2O_E2BIG;
        if (*s != ' ') args[n++] = *s;
        else if (n && args[n - 1]) args[n++] = 0;   /* one or more spaces: the next word */
    }
    if (n && args[n - 1]) args[n++] = 0;
    if (!n) return C2O_ENOENT;
    size_t dir = 5;
    for (const char *s = args; *s; s++)
        if (*s == '/') dir = 0;
    memcpy(path + dir, args, strlen(args) + 1);
    struct c2o_cred who = { .uid = uid, .gid = uid, .privs = privs };
    struct c2o_spawnx_cred q = {
        .f.x = { .path = (uint64_t)path, .path_len = strlen(path), .args = (uint64_t)args, .args_len = n,
                 .env = (uint64_t)env, .env_len = env ? strlen(env) + 1 : 0, .flags = C2O_SPAWNX_CRED | C2O_SPAWNX_FDMAP },
        .f.map = (uint64_t)map, .f.map_len = nmap, .cred = (uint64_t)&who,
    };
    return sys_spawnx(&q.f.x);
}

/* What others get for our descriptor fd: something to write to and nothing to
 * read from. Ours, if that is so; the console opened anew; else none (-1). */
static int32_t output(int32_t fd) {
    static int32_t console = -1;
    struct c2o_stat st, con;
    char none;
    if (sys_fstat(fd, &st)) return -1;
    if (sys_read(fd, &none, 0) == C2O_EBADF) return fd;     /* not open for reading */
    if (st.type != C2O_T_DEV || sys_stat(P("/dev/console"), &con) || con.ino != st.ino) return -1;
    if (console < 0) console = (int32_t)sys_open(P("/dev/console"), C2O_O_WRITE);
    return console < 0 ? -1 : console;
}

static long server, program[MAX_PROGRAMS];     /* pids; 0 once ended */
static int running, bad;                       /* programs still there; one that ended badly */

/* The next child that ends, or none until the deadline: 1 or 0. `line` (or -1):
 * the lifeline's reading end. The wait ends too once a signal has closed the
 * other one, also if that came just before it began. */
static int one_ends(uint64_t deadline, int32_t line) {
    struct c2o_wait w[2] = { { C2O_WAIT_CHILD, C2O_WAIT_READ, (uint64_t)-1, 0, 0, 0 },
                             { C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)line, 0, 0, 0 } };
    int st = 0;
    if (sys_wait_many(w, line < 0 ? 1 : 2, deadline, 0) == 0) return 0;
    long pid = sys_wait(-1, &st, C2O_WNOHANG);  /* 0 after a signal */
    if (pid > 0 && pid == server) {
        server = 0;
        if (st) bad = 1;
    }
    for (int i = 0; pid > 0 && i < MAX_PROGRAMS; i++)
        if (program[i] == pid) {
            program[i] = 0;
            running--;
            if (st) bad = 1;
        }
    return 1;
}

static void end_all(int sig) {
    if (server) sys_kill(server, sig);
    for (int i = 0; i < MAX_PROGRAMS; i++)
        if (program[i]) sys_kill(program[i], sig);
}

int main(int argc, char **argv) {
    int first = 1, input = 0;
    if (argc > 1 && !strcmp(argv[1], "-i")) input = 1, first = 2;
    if (argc <= first || argc - first > MAX_PROGRAMS) {
        print("desk [-i] PROGRAM...: a desktop with up to 16 programs, each with its arguments in quotes\n");
        return 2;
    }
    long screen = sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE);
    if (screen < 0) {
        print(screen == C2O_EBUSY ? "desk: the screen is in use\n" : screen == C2O_EPRIV ? "desk: you may not take the screen\n"
                                                                                       : "desk: no /dev/display0\n");
        return 1;
    }
    int32_t way[2], line[2];
    long r;
    if ((r = sys_channel_create(way)) || (r = sys_pipe(line))) fail(NAME, "a channel and a pipe", r);
    life = line[1];
    set_handler(C2O_SIGINT, on_signal, 0, 0);
    set_handler(C2O_SIGTERM, on_signal, 0, 0);
    set_handler(C2O_SIGHUP, on_signal, 0, 0);

    int32_t out = output(1), err = output(2);
    int32_t for_server[] = { line[0], out, err, way[0], (int32_t)screen };
    server = start("winserver", SERVER_UID, C2O_PRIV_URGENT, for_server, 5, 0);
    if (server < 0) fail(NAME, "start of /bin/winserver", server);
    sys_close(screen);                          /* the server's alone from now on */
    int32_t for_programs[] = { input ? 0 : -1, out, err, way[1] };
    for (int i = first; i < argc; i++) {
        long pid = start(argv[i], PERSON_UID, 0, for_programs, 4, WIN_ENV "3");
        if (pid > 0) {
            program[running++] = pid;
            continue;
        }
        print("desk: can't start ");
        print(argv[i]);
        print(" (");
        print_num(pid);
        print(")\n");
        bad = 1;
    }

    /* Asked to end, it doesn't wait for the others to agree: the server may be
     * stuck, and a program may ignore everything. */
    while (server && running && !asked) one_ends(~0ull, line[0]);
    int lost = !server && !asked, killed = 0;
    /* Without a server the programs lose their connection, and without the
     * lifeline the server ends. Who doesn't take the hint is killed. Nothing is
     * printed before that is done: a full log would stop us here. */
    let_go();
    uint64_t until = (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC) + END_MS * 1000000ull;
    while ((server || running) && one_ends(until, -1)) {}
    if (server || running) {
        killed = 1;
        end_all(C2O_SIGKILL);
        while (server || running) one_ends(~0ull, -1);
    }
    if (lost) print("c2o: user: desk: the window server ended\n");
    if (killed) print("c2o: user: desk: killed what was left\n");
    print(asked ? "c2o: user: desk: ended by a signal\n" : "c2o: user: desk: ended\n");
    return bad || lost;
}
