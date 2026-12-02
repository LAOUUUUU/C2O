/* W1: x18 holds the TEB from the first instruction on and survives system
 * calls and preemption (the kernel saves it in the trap frame). The TEB's
 * Self field points at itself and its PEB is the process's. Our own code. */
#include "w1lib.h"

int main(void) {
    struct nt_teb *t = w1_teb();
    if (!t || t->tib.self != (uint64_t)(uintptr_t)t || !t->peb) { w1_print("win: x18 FAIL: TEB\n"); return 1; }
    uint64_t start = (uint64_t)(uintptr_t)t;
    volatile uint64_t spin = 0;
    for (int round = 0; round < 200; round++) {
        w1_write("", 0);                          /* a system call */
        for (int i = 0; i < 200000; i++) spin += (uint64_t)i;   /* long enough to be preempted */
        if ((uint64_t)(uintptr_t)w1_teb() != start) { w1_print("win: x18 FAIL: changed\n"); return 1; }
    }
    w1_print("win: x18 ok\n");
    return 0;
}
