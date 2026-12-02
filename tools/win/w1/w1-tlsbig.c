/* W1: a TLS template bigger than ntdll v0's 16 KiB block: the loader must
 * end the program with STATUS_NO_MEMORY (0xC0000017, so the shell sees 23)
 * before main runs, never write past the block. Our own code. */
#include "w1lib.h"

__declspec(thread) char tls_huge[20000] = { 1 };

int main(void) {
    w1_print("win: tlsbig FAIL: main ran\n");
    return tls_huge[0];
}
