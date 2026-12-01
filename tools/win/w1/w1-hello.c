/* W1: the first Windows program: prints a line through our ntdll and
 * exits 0. Our own code. */
#include "w1lib.h"

int main(void) {
    long n = w1_write("win: hello from an ARM64 .exe\n", 30);
    if (n != 30) { w1_print("win: hello FAIL: NtWriteFile returned "); w1_hex((uint64_t)n); w1_print("\n"); return 1; }
    return 0;
}
