/* W1: thread-local storage. The template's values, its zero fill, the
 * callback running before main (and seeing the values), the TEB+0x58 array
 * the compiled code reads, writes staying in the block. Our own code. */
#include "w1lib.h"

__declspec(thread) int tls_init = 5;
__declspec(thread) int tls_zero;
__declspec(thread) char tls_big[2000] = { 1, 2, 3 };
static int seen;

static void __stdcall on_tls(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reserved;
    if (reason == 1) seen = (tls_init == 5 && tls_big[2] == 3) ? 1 : 2;
}
__attribute__((section(".CRT$XLB"), used)) static void (__stdcall *const cb)(void *, unsigned long, void *) = on_tls;

int main(void) {
    int bad = 0;
    if (seen != 1) bad |= 1;
    if (tls_init != 5 || tls_zero != 0 || tls_big[0] != 1 || tls_big[1999] != 0) bad |= 2;
    tls_init = 9; tls_zero = 4; tls_big[1999] = 7;
    if (tls_init != 9 || tls_zero != 4 || tls_big[1999] != 7) bad |= 4;
    uint64_t *array = (uint64_t *)(uintptr_t)w1_teb()->thread_local_storage;
    uint64_t block = array ? array[0] : 0;
    uint64_t addr = (uint64_t)(uintptr_t)&tls_init;
    if (!array || addr < block || addr >= block + 16384) bad |= 8;
    if (bad) { w1_print("win: tls FAIL "); w1_hex((uint64_t)bad); w1_print("\n"); return 1; }
    w1_print("win: tls ok\n");
    return 0;
}
