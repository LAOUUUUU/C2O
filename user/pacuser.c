/* PAuth at EL0 (c2o.test=pauth-cpus): sign a fixed pointer with the APIA
 * key twice, with a system call in between, and hand both signatures to
 * the kernel's test in a getpid call (x2 = the marker). The kernel checks
 * EL0 signs with its own key, never the kernel's. PACIA1716 is a hint: a
 * NOP (the pointer comes back unchanged) without PAuth. */
#include "c2o.h"
#include "harden.h"

static unsigned long sign(void) {
    register unsigned long x17 __asm__("x17") = C2O_PAC_PTR;
    register unsigned long x16 __asm__("x16") = C2O_PAC_MOD;
    __asm__ volatile("hint #8" : "+r"(x17) : "r"(x16));
    return x17;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    unsigned long a = sign();
    sys_yield();
    unsigned long b = sign();
    c2o_syscall4(SYS_GETPID, (long)a, (long)b, (long)C2O_PAC_MAGIC, 0);
    print("c2o: user: pacuser signed twice\n");
    return a == b ? 0 : 1;
}
