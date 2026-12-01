/* Every native system call, with good and bad arguments. */
#include "c2o.h"

#define N "syscalls"

int main(long arg) {
    (void)arg;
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
    long child = spawn_str("hello", 42);
    if (child <= 0 || child == pid) fail(N, "spawn hello", child);
    int status = -1;
    if ((r = sys_wait(child, &status)) != child) fail(N, "wait", r);
    if (status != 42) fail(N, "child status", status);
    if ((r = sys_wait(child, &status)) != C2O_ECHILD) fail(N, "wait twice", r);
    /* A program can't fake a kill status: its codes are 0-255. */
    child = spawn_str("hello", -128);
    if ((r = sys_wait(child, &status)) != child || status != 128) fail(N, "exit(-128) status", status);
    if ((r = sys_wait(pid, 0)) != C2O_ECHILD) fail(N, "wait for itself", r);
    if ((r = sys_wait(12345, 0)) != C2O_ECHILD) fail(N, "wait for nobody", r);
    if ((r = spawn_str("no-such-program", 0)) != C2O_ENOENT) fail(N, "spawn missing", r);
    if ((r = sys_spawn("hello", 0, 0)) != C2O_EINVAL) fail(N, "spawn empty name", r);
    if ((r = sys_spawn("hellohellohellohello", 20, 0)) != C2O_EINVAL) fail(N, "spawn long name", r);
    /* Status pointer may be 0. */
    child = spawn_str("hello", 0);
    if ((r = sys_wait(child, 0)) != child) fail(N, "wait without status", r);
    /* A grandchild left behind is the kernel's to reap. */
    if ((r = spawn_str("hello", 3)) <= 0) fail(N, "spawn orphan", r);

    print("c2o: user: syscalls ok (pid ");
    print_num(pid);
    print(", slept ");
    print_num(took);
    print(" ms)\n");
    return 0;
}
