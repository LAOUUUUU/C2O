/* The W0 test program: exercises what the PE parser must read. Imports by
 * name and by ordinal, a delay-loaded DLL, a TLS variable and a callback,
 * relocated pointers, a big stack frame (__chkstk) and .pdata. W0 only
 * parses it; W1 runs it. Our own code. */
#include <stdint.h>

__declspec(dllimport) int td_add(int a, int b);
__declspec(dllimport) int td_mul(int a, int b);      /* by ordinal (@7 NONAME) */
__declspec(dllimport) int dd_value(void);            /* delay-loaded */

__declspec(thread) int tls_value = 5;
static int seen_attach;

static void __stdcall on_tls(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reserved;
    if (reason == 1) seen_attach = 1;                /* DLL_PROCESS_ATTACH */
}
__attribute__((section(".CRT$XLB"), used)) static void (__stdcall *const tls_cb)(void *, unsigned long, void *) = on_tls;

static const char *const greeting[] = { "hello", "from", "C2O" };   /* relocated pointers */

__attribute__((noinline)) static int deep(int x) {
    volatile char frame[20000];                      /* > 4 KiB: calls __chkstk */
    frame[x] = (char)x;
    return frame[x] + greeting[x & 1][0];
}

int main(void) {
    return td_add(1, 2) + td_mul(3, 4) + dd_value() + tls_value + seen_attach + deep(3);
}
