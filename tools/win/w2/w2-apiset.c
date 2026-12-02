/* W2: a program importing from an API set contract by its name. */
#include "w2lib.h"
__declspec(dllimport) int h_value(void);
int main(void) {
    uint64_t h, g;
    int ok = h_value() == 8 && w2_handle("w2-apihost.dll", &h) == 0 &&
             w2_handle("ext-c2o-w2test-l1-1-3", &g) == 0 && g == h;
    w2_say(ok ? "win: apiset ok" : "win: apiset FAIL", 0, 0);
    return ok ? 0 : 1;
}
