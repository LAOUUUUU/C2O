/* Faults the kernel must turn into a killed process, picked by arg. */
#include "c2o.h"

static const char rodata[] = "read only";
static volatile int depth_limit = 1 << 30;   /* never reached: the guard page is */
static int recurse(int n) {
    volatile char pad[512];
    pad[0] = (char)n;
    if (n > depth_limit) return 0;
    return recurse(n + 1) + pad[0];
}

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    print("c2o: user: fault: case ");
    print_num(arg);
    print("\n");
    switch (arg) {
    case 0: return *(volatile int *)0;                                  /* null read */
    case 1: *(volatile uint32_t *)(uintptr_t)&main = 0; break;          /* write to text */
    case 2: {                                                           /* run the stack */
        volatile uint32_t code[2] = { 0xd65f03c0, 0 };                  /* ret */
        ((void (*)(void))(uintptr_t)code)();
        break;
    }
    case 3: return *(volatile int *)0xffff000040200000ull;              /* read the kernel */
    case 4: __asm__ volatile("udf #0"); break;                          /* undefined */
    case 5: return recurse(0);                                          /* stack overflow */
    case 6: ((void (*)(void))0xffff000040200000ull)(); break;           /* run kernel text */
    case 7: *(volatile char *)(uintptr_t)rodata = 'x'; break;           /* write rodata */
    case 8: __asm__ volatile("brk #1"); break;
    case 9: __asm__ volatile("msr daifclr, #2"); break;                 /* privileged */
    case 10: { uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return (int)v; }   /* counter */
    case 11: __asm__ volatile("msr cntv_ctl_el0, xzr"); break;          /* the kernel's timer */
    }
    print("c2o: user: fault: FAIL still alive\n");
    return 1;
}
