/* W2 test DLL with static TLS (a start-up DLL): a template value, a
 * 64-byte aligned variable, a TLS callback that runs before DllMain.
 * Our own code. */
#include "w2lib.h"
__declspec(thread) int t_val = 77;
__declspec(thread) __declspec(align(64)) char t_aligned[100] = { 9 };
static int cb_seen;
static void __stdcall on_tls(void *module, unsigned long reason, void *reserved) {
    (void)module;
    if (reason == 1) cb_seen = t_val == 77;
    w2_say("win: tls-callback w2tls", reason == 1 ? " attach" : reason == 0 ? " detach" : " other",
           reserved ? " static" : " dynamic");
}
__attribute__((section(".CRT$XLB"), used)) static void (__stdcall *const cb)(void *, unsigned long, void *) = on_tls;
int t_get(void) {
    int bad = ((uintptr_t)t_aligned & 63) || t_aligned[0] != 9 || !cb_seen;
    return bad ? 1000 : t_val++;
}
int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) {
    (void)module;
    w2_dllmain(cb_seen || reason != 1 ? "w2tls" : "w2tls (callback missing)", reason, reserved);
    return 1;
}
