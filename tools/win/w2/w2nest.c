/* W2 test DLL that loads DLLs while being loaded: its first TLS callback
 * loads w2tls (whose own callbacks then run inside ours), its second must
 * still run after that, and its DllMain loads w2d (and calls it) and a DLL
 * whose DllMain fails. Windows allows this (discouraged): load operations
 * nest under the loader lock. Our own code. */
#include "w2lib.h"
__declspec(thread) int n_tls = 1;
static int cb1_ok, cb2_seen, main_ok;
__declspec(dllimport) int d_value(void);            /* a static import too */
static void __stdcall cb1(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reserved;
    uint64_t h;
    if (reason == 1) cb1_ok = w2_load("w2tls", 0, &h) == 0;
}
static void __stdcall cb2(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reserved;
    if (reason == 1) cb2_seen = cb1_ok;
}
__attribute__((section(".CRT$XLB"), used)) static void (__stdcall *const c1)(void *, unsigned long, void *) = cb1;
__attribute__((section(".CRT$XLC"), used)) static void (__stdcall *const c2)(void *, unsigned long, void *) = cb2;
int nest_ok(void) { return cb1_ok && cb2_seen && main_ok && n_tls == 1 && d_value() == 4; }
int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) {
    (void)module;
    w2_dllmain("w2nest", reason, reserved);
    if (reason == 1) {
        uint64_t d = 0, x = 0, va = 0;
        int a = w2_load("w2d", 0, &d) == 0;
        int b = w2_load("w2fail", 0, &x) == (long)0xC0000142u && !x;
        int c = a && w2_proc(d, "d_value", 0, &va) == 0 && ((int (*)(void))(uintptr_t)va)() == 4;
        main_ok = a && b && c;
    }
    return 1;
}
