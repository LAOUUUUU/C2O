/* K8: environments, big argument blocks and the start-up block through
 * spawnx/execx, the native start registers (x2 = envp) and the 32-bit exit
 * value. Our own code.
 *   envtest                 the parent: runs every check below (started
 *                           by the kernel with env K8ENV=1 TWO=2)
 *   envtest child           env must be C=3; exits 0x1234 (status 0x34)
 *   envtest empty           started by the old spawn: no environment
 *   envtest big N           N strings "a" after the first three
 *   envtest after           exec'd by execx with env E=x */
#include "c2o.h"

#define N "envtest"

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static struct c2o_spawnx req(const char *path, const char *args, size_t args_len, const char *env, size_t env_len) {
    struct c2o_spawnx r = { (uint64_t)path, strlen(path), (uint64_t)args, args_len, (uint64_t)env, env_len, 0, 0, 0 };
    return r;
}

static long wait_status(long pid) {
    int st = -1000;
    if (pid <= 0) fail(N, "spawnx", pid);
    if (sys_wait(pid, &st, 0) != pid) fail(N, "wait", pid);
    return st;
}

/* argv, then envp right after argv's NULL, both on the stack under the
 * strings; tpidrro 0 for native programs. */
static void check_layout(int argc, char **argv, char **envp) {
    if (((uintptr_t)argv & 15) || argv[argc] != 0) fail(N, "argv alignment or end", argc);
    if (envp != argv + argc + 1) fail(N, "envp right after argv", (long)(envp - argv));
    if (read_tpidrro() != 0) fail(N, "tpidrro_el0 is 0 for native", (long)read_tpidrro());
}

static char big[C2O_ARGSX_MAX + 16];

/* "envtest\0big\0<n>\0" then n strings of "a": the block, its length. */
static size_t big_args(long n) {
    size_t k = 0;
    memcpy(big, "envtest\0big\0", 12);
    k = 12;
    char num[24];
    int d = 0;
    long u = n;
    do { num[d++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (d) big[k++] = num[--d];
    big[k++] = 0;
    for (long i = 0; i < n; i++) { big[k++] = 'a'; big[k++] = 0; }
    return k;
}

static void parent(void) {
    static const char cargs[] = "envtest\0child", cenv[] = "C=3";
    struct c2o_spawnx r = req("/bin/envtest", cargs, sizeof cargs, cenv, sizeof cenv);
    static const char blob[] = "opaque start-up block: native programs never see it";
    r.startup = (uint64_t)blob;
    r.startup_len = sizeof blob;
    if (wait_status(sys_spawnx(&r)) != 0x34) fail(N, "child's status is its value & 0xff", 0);

    static const char eargs[] = "envtest\0empty";
    if (wait_status(sys_spawn(P("/bin/envtest"), eargs, sizeof eargs)) != 0) fail(N, "old spawn: no env", 0);

    /* Arguments far beyond the old 1 KiB / 32 strings. */
    size_t len = big_args(C2O_ARGCX_MAX - 3);
    r = req("/bin/envtest", big, len, 0, 0);
    if (wait_status(sys_spawnx(&r)) != 0) fail(N, "4096 strings", 0);
    len = big_args(C2O_ARGCX_MAX - 2);
    r = req("/bin/envtest", big, len, 0, 0);
    if (sys_spawnx(&r) != C2O_E2BIG) fail(N, "4097 strings refused", 0);
    r = req("/bin/envtest", big, C2O_ARGSX_MAX + 1, 0, 0);
    if (sys_spawnx(&r) != C2O_E2BIG) fail(N, "args over 64 KiB refused", 0);
    r = req("/bin/envtest", cargs, sizeof cargs, big, C2O_ARGSX_MAX + 1);
    if (sys_spawnx(&r) != C2O_E2BIG) fail(N, "env over 64 KiB refused", 0);
    print("c2o: user: envtest: 4096 strings passed, limits kept\n");

    /* Bad requests change nothing. */
    r = req("/bin/envtest", cargs, sizeof cargs, cenv, sizeof cenv);
    r.flags = 1;
    if (sys_spawnx(&r) != C2O_EINVAL) fail(N, "flags", 0);
    if (sys_spawnx((const struct c2o_spawnx *)8) != C2O_EFAULT) fail(N, "request pointer", 0);
    r = req("/bin/envtest", cargs, sizeof cargs, (const char *)8, 4);
    if (sys_spawnx(&r) != C2O_EFAULT) fail(N, "env pointer", 0);
    r = req("/bin/envtest", cargs, sizeof cargs, cenv, sizeof cenv - 1);
    if (sys_spawnx(&r) != C2O_EINVAL) fail(N, "env not NUL-terminated", 0);
    r = req("/bin/envtest", cargs, sizeof cargs, cenv, sizeof cenv);
    r.startup = (uint64_t)big;
    r.startup_len = C2O_STARTUP_MAX + 1;
    if (sys_spawnx(&r) != C2O_E2BIG) fail(N, "start-up block over 64 KiB", 0);
    r = req("/bin/nothing", cargs, sizeof cargs, 0, 0);
    if (sys_spawnx(&r) != C2O_ENOENT) fail(N, "missing program", 0);
    if (sys_execx(&r) != C2O_ENOENT) fail(N, "execx of a missing program", 0);
    print("c2o: user: envtest: bad requests refused\n");

    /* execx: the new program gets the new environment. */
    static const char aargs[] = "envtest\0after", aenv[] = "E=x";
    r = req("/bin/envtest", aargs, sizeof aargs, aenv, sizeof aenv);
    sys_execx(&r);
    fail(N, "execx returned", 0);
}

int main(int argc, char **argv, char **envp) {
    check_layout(argc, argv, envp);
    if (argc == 1) {
        if (!envp[0] || !is(envp[0], "K8ENV=1") || !envp[1] || !is(envp[1], "TWO=2") || envp[2])
            fail(N, "kernel-given environment", 0);
        print("c2o: user: envtest: environment and x2 = envp ok\n");
        parent();
    }
    if (argc == 2 && is(argv[1], "child")) {
        if (!envp[0] || !is(envp[0], "C=3") || envp[1]) fail(N, "child environment", 0);
        return 0x1234;
    }
    if (argc == 2 && is(argv[1], "empty")) {
        if (envp[0]) fail(N, "no environment", 0);
        return 0;
    }
    if (argc >= 3 && is(argv[1], "big")) {
        long n = arg_num(3, argv + 0);
        (void)n;
        if (argc != C2O_ARGCX_MAX) fail(N, "argc", argc);
        for (int i = 3; i < argc; i++)
            if (!is(argv[i], "a")) fail(N, "string", i);
        return 0;
    }
    if (argc == 2 && is(argv[1], "after")) {
        if (!envp[0] || !is(envp[0], "E=x") || envp[1]) fail(N, "exec'd environment", 0);
        print("c2o: user: envtest ok\n");
        return 0;
    }
    fail(N, "mode", argc);
}
