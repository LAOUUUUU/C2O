/* W1: a program making the NT system call itself, not through ntdll, is
 * killed (the gate's immediate is right, but the SVC is not in ntdll's
 * text). Built with GATE = 0x4E, and with GATE = 0xC2 (the native gate, also
 * killed). Our own code. */
#include "w1lib.h"

int main(void) {
    w1_print("win: gate: calling the kernel directly\n");
    register long x8 __asm__("x8") = 0;           /* NTC_ABI_VERSION */
    register long x0 __asm__("x0");
    __asm__ volatile("svc %2" : "=r"(x0) : "r"(x8), "i"(GATE) : "memory");
    w1_print("win: gate FAIL: not killed\n");
    return 1;
}
