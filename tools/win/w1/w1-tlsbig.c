/* W1/W2: a TLS template bigger than ntdll v0's 16 KiB block. W1 ended the
 * program with STATUS_NO_MEMORY; since W2 every module's block is its own
 * allocation, so the whole template must arrive and main must run. Our own
 * code. */
#include "w1lib.h"

__declspec(thread) char tls_huge[20000] = { 1, [19998] = 2 };

int main(void) {
    if (tls_huge[0] != 1 || tls_huge[19998] != 2 || tls_huge[19999] != 0) {
        w1_print("win: tlsbig FAIL\n");
        return 1;
    }
    w1_print("win: tlsbig ok\n");
    return 0;
}
