/* M1 boot test: a native C2O program that uses the Darwin gate (svc #0x80,
 * getpid in x16). The kernel must kill it even while the Darwin
 * personality is loaded: a gate belongs to one personality. Our own code. */
#include "c2o.h"

int main(void) {
    print("natgate: using the Darwin gate\n");
    print_flush();
    register long x16 __asm__("x16") = 20;
    register long x0 __asm__("x0") = 0;
    __asm__ volatile("svc #0x80" : "+r"(x0) : "r"(x16) : "memory", "cc");
    print("natgate: FAIL survived\n");
    return 1;
}
