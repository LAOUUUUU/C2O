/* W2: a delay-loaded DLL: loaded on the first call (after "before"),
 * never again, by name and by ordinal. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int d_value(void);
__declspec(dllimport) int d_ord(void);
int main(void) {
    uint64_t h;
    w2_say("win: delay before", w2_handle("w2d.dll", &h) ? " (not loaded)" : " (already loaded!)", 0);
    int a = d_value(), b = d_value(), c = d_ord();
    int ok = a == 4 && b == 4 && c == 5 && w2_handle("w2d.dll", &h) == 0;
    w2_say(ok ? "win: delay ok" : "win: delay FAIL", 0, 0);
    return ok ? 0 : 1;
}
