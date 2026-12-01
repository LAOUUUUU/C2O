/* Bad pointers given to the kernel come back as C2O_EFAULT; the kernel
 * never touches them. */
#include "c2o.h"

#define N "badptr"
static const char rodata[] = "x";

int main(long arg) {
    (void)arg;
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
    if ((r = sys_spawn((const char *)8, 5, 0)) != C2O_EFAULT) fail(N, "spawn name", r);
    long child = spawn_str("hello", 0);
    if (child <= 0) fail(N, "spawn", child);
    if ((r = sys_wait(child, (int *)(uintptr_t)&main)) != C2O_EFAULT) fail(N, "status into text", r);
    if ((r = sys_wait(child, (int *)(uintptr_t)rodata)) != C2O_EFAULT) fail(N, "status into rodata", r);
    if ((r = sys_wait(child, (int *)0xffff000040200000ull)) != C2O_EFAULT) fail(N, "status into kernel", r);
    int status = -1;
    if ((r = sys_wait(child, &status)) != child || status != 0) fail(N, "wait after refusals", r);
    /* Reading text and rodata is fine. */
    if ((r = sys_write(1, rodata, 0)) != 0) fail(N, "write empty", r);
    print("c2o: user: bad pointers refused\n");
    return 0;
}
