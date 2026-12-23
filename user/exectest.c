/* exec, chosen by argv[1]. Our own code.
 *   1  exec /bin/hello 7: the parent must see 7
 *   2  failed execs return errors and change nothing
 *   3  exec a test-personality program (exits 5 through its own gate)
 *   4  exec /bin/args pid <own pid>: the pid stays (exit 7)
 *   5  dirty every FP/SIMD register, FPCR and TPIDR_EL0, then exec /bin/fp,
 *      which checks they all start at zero */
#include "c2o.h"

#define N "exectest"

static volatile long kept = 1234;

int main(int argc, char **argv) {
    long mode = arg_num(argc, argv), r;
    if (mode == 1) {
        const char *a[] = { "hello", "7", 0 };
        r = execv("/bin/hello", a);
        fail(N, "exec hello came back", r);
    }
    if (mode == 2) {
        const char *a[] = { "x", 0 };
        if ((r = execv("/bin/nope", a)) != C2O_ENOENT) fail(N, "exec missing", r);
        if ((r = execv("/etc/motd", a)) != C2O_EACCES) fail(N, "exec a file without x", r);
        r = sys_open_mode("/tmp/xtext", 10, C2O_O_WRITE | C2O_O_CREATE | C2O_O_TRUNC, 0755);
        if (r < 0 || sys_write(r, "just text\n", 10) != 10 || sys_close(r)) fail(N, "write a text file", r);
        if ((r = execv("/tmp/xtext", a)) != C2O_ENOEXEC) fail(N, "exec a text file", r);
        if ((r = sys_unlink("/tmp/xtext", 10))) fail(N, "remove it", r);
        if ((r = execv("/bin", a)) != C2O_EISDIR) fail(N, "exec a directory", r);
        if ((r = execv("/dev/console", a)) != C2O_ENOEXEC) fail(N, "exec a device", r);
        if ((r = sys_exec(P("/bin/hello"), "x", 1)) != C2O_EINVAL) fail(N, "exec args without NUL", r);
        if ((r = sys_exec(P("/bin/hello"), "x", C2O_ARGS_MAX + 1)) != C2O_E2BIG) fail(N, "exec args too long", r);
        if ((r = sys_exec("/bin/hello", 0, 0, 0)) != C2O_EINVAL) fail(N, "exec empty path", r);
        if (kept != 1234) fail(N, "memory changed by a failed exec", kept);
        print("c2o: user: exectest: failed execs left the program alone\n");
        return 0;
    }
    if (mode == 3) {
        const char *a[] = { "tpers", 0 };
        r = execv("/bin/tpers", a);
        fail(N, "exec tpers came back", r);
    }
    if (mode == 4) {
        char pid[24];
        long p = sys_getpid();
        int i = sizeof pid - 1;
        pid[i] = 0;
        do { pid[--i] = (char)('0' + p % 10); p /= 10; } while (p);
        const char *a[] = { "args", "pid", pid + i, 0 };
        r = execv("/bin/args", a);
        fail(N, "exec args came back", r);
    }
    if (mode == 5) {
        __asm__ volatile(
            "mov x9, #0x5555\n"
            "dup v0.2d, x9\n dup v1.2d, x9\n dup v2.2d, x9\n dup v3.2d, x9\n"
            "dup v4.2d, x9\n dup v5.2d, x9\n dup v6.2d, x9\n dup v7.2d, x9\n"
            "dup v8.2d, x9\n dup v9.2d, x9\n dup v10.2d, x9\n dup v11.2d, x9\n"
            "dup v12.2d, x9\n dup v13.2d, x9\n dup v14.2d, x9\n dup v15.2d, x9\n"
            "dup v16.2d, x9\n dup v17.2d, x9\n dup v18.2d, x9\n dup v19.2d, x9\n"
            "dup v20.2d, x9\n dup v21.2d, x9\n dup v22.2d, x9\n dup v23.2d, x9\n"
            "dup v24.2d, x9\n dup v25.2d, x9\n dup v26.2d, x9\n dup v27.2d, x9\n"
            "dup v28.2d, x9\n dup v29.2d, x9\n dup v30.2d, x9\n dup v31.2d, x9\n"
            "mov x9, #(1 << 22)\n msr fpcr, x9\n mov x9, #1\n msr fpsr, x9\n"
            "mov x9, #0x7777\n msr tpidr_el0, x9\n"
            : : : "x9", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10",
              "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21", "v22",
              "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31");
        sys_yield();                  /* the dirty state goes through a switch too */
        const char *a[] = { "fp", "6", 0 };
        r = execv("/bin/fp", a);
        fail(N, "exec fp came back", r);
    }
    return 99;
}
