/* W2: a delay-loaded DLL: loaded on the first call (after "before"),
 * never again, by name and by ordinal. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int d_value(void);
__declspec(dllimport) int d_ord(void);
extern char __ImageBase;
/* The module handle slot of our first delay-load descriptor (data directory
 * 13; the slot's RVA is the descriptor's third field). */
static uint64_t handle_slot(void) {
    const uint8_t *b = (const uint8_t *)&__ImageBase;
    uint32_t lfanew = *(const uint32_t *)(b + 0x3c);
    uint32_t dir = *(const uint32_t *)(b + lfanew + 4 + 20 + 112 + 8 * 13);
    uint32_t hrva = *(const uint32_t *)(b + dir + 8);
    return *(const uint64_t *)(b + hrva);
}
int main(void) {
    uint64_t h;
    w2_say("win: delay before", w2_handle("w2d.dll", &h) ? " (not loaded)" : " (already loaded!)", 0);
    int a = d_value(), b = d_value(), c = d_ord();
    int ok = a == 4 && b == 4 && c == 5 && w2_handle("w2d.dll", &h) == 0 && handle_slot() == h;
    w2_say(ok ? "win: delay ok" : "win: delay FAIL", 0, 0);
    return ok ? 0 : 1;
}
