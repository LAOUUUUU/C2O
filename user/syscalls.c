/* Every native system call, with good and bad arguments. */
#include "c2o.h"

#define N "syscalls"

int main(void) {
    long pid = sys_getpid();
    if (pid <= 0) fail(N, "getpid", pid);
    static const char line[] = "c2o: user: syscalls: write\n";
    long r = sys_write(1, line, sizeof line - 1);
    if (r != (long)sizeof line - 1) fail(N, "write length", r);
    if ((r = sys_write(2, "c2o: user: syscalls: stderr\n", 28)) != 28) fail(N, "write fd 2", r);
    if ((r = sys_write(5, line, 4)) != C2O_EBADF) fail(N, "write fd 5", r);
    if ((r = sys_write(1, line, 0)) != 0) fail(N, "write nothing", r);
    if ((r = c2o_syscall(99, 0, 0, 0)) != C2O_ENOSYS) fail(N, "call 99", r);
    if ((r = c2o_syscall(-1, 0, 0, 0)) != C2O_ENOSYS) fail(N, "call -1", r);
    if ((r = c2o_syscall(SYS_COUNT, 0, 0, 0)) != C2O_ENOSYS) fail(N, "call SYS_COUNT", r);
    if ((r = sys_yield()) != 0) fail(N, "yield", r);

    long t0 = sys_clock_ms();
    if ((r = sys_sleep_ms(50)) != 0) fail(N, "sleep", r);
    long took = sys_clock_ms() - t0;
    if (took < 50 || took > 1000) fail(N, "sleep 50 ms took", took);

    /* A child that exits with its argument. */
    long child = run_num("hello", 42);
    if (child != 42) fail(N, "child status", child);
    static const char args42[] = "hello\0" "42";
    child = sys_spawn(P("/bin/hello"), args42, sizeof args42);
    if (child <= 0 || child == pid) fail(N, "spawn hello", child);
    int status = -1;
    if ((r = sys_wait(child, &status, 0)) != child) fail(N, "wait", r);
    if (status != 42) fail(N, "child status", status);
    if ((r = sys_wait(child, &status, 0)) != C2O_ECHILD) fail(N, "wait twice", r);
    /* A program can't fake a kill status: its codes are 0-255. */
    if ((r = run_num("hello", -128)) != 128) fail(N, "exit(-128) status", r);
    if ((r = sys_wait(pid, 0, 0)) != C2O_ECHILD) fail(N, "wait for itself", r);
    if ((r = sys_wait(12345, 0, 0)) != C2O_ECHILD) fail(N, "wait for nobody", r);
    if ((r = sys_wait(0, 0, 0)) != C2O_ECHILD) fail(N, "wait for 0", r);
    if ((r = sys_wait(-2, 0, 0)) != C2O_ECHILD) fail(N, "wait for -2", r);
    if ((r = sys_wait(-1, 0, 0)) != C2O_ECHILD) fail(N, "wait for any, none", r);
    if ((r = sys_wait(-1, 0, 4)) != C2O_EINVAL) fail(N, "wait flags", r);
    if ((r = sys_spawn(P("/bin/no-such-program"), 0, 0)) != C2O_ENOENT) fail(N, "spawn missing", r);
    if ((r = sys_spawn("/bin/hello", 0, 0, 0)) != C2O_EINVAL) fail(N, "spawn empty path", r);
    if ((r = sys_spawn(P("/bin/hello"), "x", 1)) != C2O_EINVAL) fail(N, "spawn args without NUL", r);
    if ((r = sys_spawn(P("/bin/hello"), "x", C2O_ARGS_MAX + 1)) != C2O_E2BIG) fail(N, "spawn args too long", r);
    if ((r = sys_spawn(P("hello"), 0, 0)) != C2O_ENOENT) fail(N, "spawn relative", r);   /* cwd is / */
    /* A NUL inside a path is refused, never cut short to "/bin/hello". */
    if ((r = sys_spawn("/bin/hello\0zz", 13, 0, 0)) != C2O_EINVAL) fail(N, "spawn path with a NUL", r);
    if ((r = sys_open("/etc/motd\0x", 11, C2O_O_READ)) != C2O_EINVAL) fail(N, "open path with a NUL", r);
    /* C2O_WNOHANG returns at once while the only child still runs. */
    long slow = sys_spawn(P("/bin/spin"), "spin\0" "300", 9);
    long t1 = sys_clock_ms();
    if ((r = sys_wait(-1, &status, C2O_WNOHANG)) != 0) fail(N, "wait nohang with a running child", r);
    if ((r = sys_wait(slow, &status, C2O_WNOHANG)) != 0) fail(N, "wait nohang for that child", r);
    if (sys_clock_ms() - t1 > 150) fail(N, "wait nohang blocked", sys_clock_ms() - t1);
    if ((r = sys_wait(slow, &status, 0)) != slow || status != 0) fail(N, "wait for the slow child", r);
    /* Status pointer may be 0. */
    child = sys_spawn(P("/bin/hello"), 0, 0);
    if ((r = sys_wait(child, 0, 0)) != child) fail(N, "wait without status", r);
    /* Any child, and not blocking. */
    long a = run_num("hello", 0), b;
    (void)a;
    a = sys_spawn(P("/bin/spin"), "spin\0" "100", 9);
    b = sys_spawn(P("/bin/hello"), "hello\0" "9", 8);
    if (a <= 0 || b <= 0) fail(N, "spawn two", a);
    if ((r = sys_wait(-1, &status, C2O_WNOHANG)) != 0 && r != b) fail(N, "wait nohang", r);
    long first = r ? r : sys_wait(-1, &status, 0);
    if (first != b || status != 9) fail(N, "wait any: the quick one first", first);
    if ((r = sys_wait(-1, &status, 0)) != a || status != 0) fail(N, "wait any: then the slow one", r);
    /* A grandchild left behind is the kernel's to reap. */
    if ((r = sys_spawn(P("/bin/hello"), "hello\0" "3", 8)) <= 0) fail(N, "spawn orphan", r);

    print("c2o: user: syscalls ok (pid ");
    print_num(pid);
    print(", slept ");
    print_num(took);
    print(" ms)\n");
    return 0;
}
