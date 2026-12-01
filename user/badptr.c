/* Bad pointers given to the kernel come back as C2O_EFAULT; the kernel
 * never touches them. */
#include "c2o.h"

#define N "badptr"
static const char rodata[] = "x";

int main(void) {
    long r;
    char stack_buf[8] = "ok";
    if ((r = sys_write(1, 0, 5)) != C2O_EFAULT) fail(N, "write from null", r);
    if ((r = sys_write(1, (void *)0xffff000040200000ull, 8)) != C2O_EFAULT) fail(N, "write from kernel", r);
    if ((r = sys_write(1, (void *)0x500000000ull, 8)) != C2O_EFAULT) fail(N, "write from a hole", r);
    if ((r = sys_write(1, (void *)(USER_STACK_TOP - 4), 8)) != C2O_EFAULT) fail(N, "write past the stack", r);
    if ((r = sys_write(1, (void *)(USER_STACK_TOP - USER_STACK_SIZE - 8), 8)) != C2O_EFAULT)
        fail(N, "write from the guard page", r);
    if ((r = sys_write(1, stack_buf, ~0ul)) != C2O_EFAULT) fail(N, "write huge", r);
    if ((r = sys_write(1, stack_buf, 0x7fffffffffffull)) != C2O_EFAULT) fail(N, "write long", r);
    if ((r = sys_spawn((const char *)8, 5, 0, 0)) != C2O_EFAULT) fail(N, "spawn path", r);
    if ((r = sys_spawn(P("/bin/hello"), (const char *)8, 4)) != C2O_EFAULT) fail(N, "spawn args", r);
    if ((r = sys_exec((const char *)8, 5, 0, 0)) != C2O_EFAULT) fail(N, "exec path", r);
    if ((r = sys_exec(P("/bin/hello"), (const char *)0xffff000040200000ull, 4)) != C2O_EFAULT) fail(N, "exec args", r);
    /* File calls. */
    if ((r = sys_open((const char *)8, 5, C2O_O_READ)) != C2O_EFAULT) fail(N, "open path", r);
    if ((r = sys_mkdir((const char *)0xffff000040200000ull, 5)) != C2O_EFAULT) fail(N, "mkdir path", r);
    if ((r = sys_unlink((const char *)0x500000000ull, 5)) != C2O_EFAULT) fail(N, "unlink path", r);
    if ((r = sys_chdir((const char *)8, 1)) != C2O_EFAULT) fail(N, "chdir path", r);
    if ((r = sys_stat(P("/etc/motd"), (struct c2o_stat *)(uintptr_t)rodata)) != C2O_EFAULT) fail(N, "stat into rodata", r);
    if ((r = sys_getcwd((char *)(uintptr_t)&main, 100)) != C2O_EFAULT) fail(N, "getcwd into text", r);
    long fd = sys_open(P("/etc/motd"), C2O_O_READ);
    if (fd < 0) fail(N, "open motd", fd);
    if ((r = sys_read(fd, (void *)(uintptr_t)rodata, 4)) != C2O_EFAULT) fail(N, "read into rodata", r);
    if ((r = sys_read(fd, (void *)0xffff000040200000ull, 4)) != C2O_EFAULT) fail(N, "read into kernel", r);
    if ((r = sys_fstat(fd, (struct c2o_stat *)0)) != C2O_EFAULT) fail(N, "fstat into null", r);
    if ((r = sys_read(fd, stack_buf, 2)) != 2) fail(N, "read after refusals", r);   /* nothing was used up */
    sys_close(fd);
    fd = sys_open(P("/"), C2O_O_READ);
    if ((r = sys_readdir(fd, (struct c2o_dirent *)(uintptr_t)&main)) != C2O_EFAULT) fail(N, "readdir into text", r);
    sys_close(fd);
    if ((r = sys_read(0, (void *)(uintptr_t)rodata, 4)) != C2O_EFAULT) fail(N, "console read into rodata", r);
    long child = sys_spawn(P("/bin/hello"), 0, 0);
    if (child <= 0) fail(N, "spawn", child);
    if ((r = sys_wait(child, (int *)(uintptr_t)&main, 0)) != C2O_EFAULT) fail(N, "status into text", r);
    if ((r = sys_wait(child, (int *)(uintptr_t)rodata, 0)) != C2O_EFAULT) fail(N, "status into rodata", r);
    if ((r = sys_wait(child, (int *)0xffff000040200000ull, 0)) != C2O_EFAULT) fail(N, "status into kernel", r);
    int status = -1;
    if ((r = sys_wait(child, &status, 0)) != child || status != 0) fail(N, "wait after refusals", r);
    /* Reading text and rodata is fine. */
    if ((r = sys_write(1, rodata, 0)) != 0) fail(N, "write empty", r);
    print("c2o: user: bad pointers refused\n");
    return 0;
}
