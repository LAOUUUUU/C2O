/* A native program that uses another ABI's system call gate: the kernel
 * must kill it (and only it). arg 0: svc #0x80 (Darwin's), 1: svc #0
 * (Linux's), 2: svc #0x7E (the test personality's). */
#include "c2o.h"

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    print("c2o: user: gate: trying a foreign svc\n");
    register long x8 __asm__("x8") = SYS_EXIT;
    register long x0 __asm__("x0") = 0;
    register long x16 __asm__("x16") = 1;
    if (arg == 0) __asm__ volatile("svc #0x80" : "+r"(x0) : "r"(x8), "r"(x16) : "memory");
    else if (arg == 1) __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x16) : "memory");
    else __asm__ volatile("svc #0x7E" : "+r"(x0) : "r"(x8), "r"(x16) : "memory");
    print("c2o: user: gate: FAIL still alive\n");
    return 1;
}
