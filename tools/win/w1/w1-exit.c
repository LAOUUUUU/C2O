/* W1: ends with a full 32-bit NTSTATUS; the native side sees its low byte
 * (0x05) and the personality keeps the rest. Our own code. */
#include "w1lib.h"

int main(void) {
    w1_print("win: exit with 0xC0000005\n");
    NtTerminateProcess((uint64_t)-1, (long)(int32_t)0xC0000005u);
    w1_print("win: exit FAIL: still running\n");
    return 1;
}
