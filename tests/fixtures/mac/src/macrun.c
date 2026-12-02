/* M2 boot test helper (a native C2O program): run a program with an
 * environment, which the shell can't give yet.
 *   macrun [NAME=VALUE...] PROGRAM [ARG...]
 * Leading arguments with '=' are the environment; the rest is the
 * program's argv (argv[0] = PROGRAM). Prints the child's status when it
 * ends. Our own code. */
#include "c2o.h"

static char args[4096], env[4096];

static size_t append(char *buf, size_t at, const char *s) {
    size_t n = strlen(s) + 1;
    if (at + n > sizeof args) fail("macrun", "arguments too long", (long)at);
    memcpy(buf + at, s, n);
    return at + n;
}

static int has_eq(const char *s) {
    for (; *s; s++)
        if (*s == '=') return 1;
    return 0;
}

int main(int argc, char **argv) {
    int i = 1;
    size_t elen = 0, alen = 0;
    for (; i < argc && has_eq(argv[i]); i++) elen = append(env, elen, argv[i]);
    if (i == argc) fail("macrun", "no program", 0);
    const char *path = argv[i];
    for (; i < argc; i++) alen = append(args, alen, argv[i]);
    struct c2o_spawnx r = { (uint64_t)path, strlen(path), (uint64_t)args, alen, (uint64_t)env, elen, 0, 0, 0 };
    long pid = sys_spawnx(&r);
    if (pid <= 0) fail("macrun", "spawnx", pid);
    int st = -1000;
    if (sys_wait(pid, &st, 0) != pid) fail("macrun", "wait", pid);
    print("macrun: status ");
    print_num(st);
    print("\n");
    return 0;
}
