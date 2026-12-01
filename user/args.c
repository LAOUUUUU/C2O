/* Checks the arguments it was started with and exits with argc (or 7 for
 * the special checks below, 1 on any failure). Our own code.
 *   args one "" "three three"   the strings, in order
 *   args pid N                  still pid N (after an exec)
 *   args cwd DIR                started in DIR
 *   args fds                    only fd 0-2 were inherited */
#include "c2o.h"

#define N "args"

static int is(const char *a, const char *b) { return !strcmp(a, b); }

int main(int argc, char **argv) {
    if (((uintptr_t)argv & 15) || argv[argc] != 0) fail(N, "argv alignment or end", argc);
    if (argc >= 1 && (uintptr_t)argv[0] < (uintptr_t)argv) fail(N, "strings above argv", 0);
    if (argc == 1 && !is(argv[0], "/bin/args")) fail(N, "argv[0] is the path", 0);
    if (argc == 4 && is(argv[1], "one")) {
        if (!is(argv[0], "args") || !is(argv[2], "") || !is(argv[3], "three three")) fail(N, "strings", 4);
        print("c2o: user: args: 4 strings ok\n");
    }
    if (argc == C2O_ARGC_MAX) {
        for (int i = 0; i < C2O_ARGC_MAX - 1; i++)
            if (!is(argv[i], "x")) fail(N, "short string", i);
        if (strlen(argv[C2O_ARGC_MAX - 1]) != C2O_ARGS_MAX - (C2O_ARGC_MAX - 1) * 2 - 1) fail(N, "long string", 0);
        print("c2o: user: args: 32 strings ok\n");
    }
    if (argc == 3 && is(argv[1], "pid")) {
        long want = arg_num(2, argv + 1);
        if (sys_getpid() != want) fail(N, "pid kept across exec", sys_getpid());
        return 7;
    }
    if (argc == 3 && is(argv[1], "cwd")) {
        char cwd[C2O_PATH_MAX];
        if (sys_getcwd(cwd, sizeof cwd) < 0 || !is(cwd, argv[2])) fail(N, "inherited directory", 0);
        return 7;
    }
    if (argc == 2 && is(argv[1], "fds")) {
        struct c2o_stat st;
        long r;
        for (int fd = 0; fd < 3; fd++)
            if ((r = sys_fstat(fd, &st)) != 0) fail(N, "fd 0-2 inherited", fd);
        for (int fd = 3; fd < C2O_FD_MAX; fd++)
            if ((r = sys_fstat(fd, &st)) != C2O_EBADF) fail(N, "only fd 0-2", fd);
        return 7;
    }
    return argc;
}
