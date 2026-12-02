/* W2: imports that are forwarders: by name, by ordinal, two hops through
 * a DLL loaded only for the forwarder, and to an API set contract.
 * Our own code. */
#include "w2lib.h"
__declspec(dllimport) int f_value(void);
__declspec(dllimport) int f_ord(void);
__declspec(dllimport) int f_chain(void);
__declspec(dllimport) int f_api(void);

int main(void) {
    int ok = f_value() == 4 && f_ord() == 5 && f_chain() == 4 && f_api() == 8;
    uint64_t h;
    ok &= w2_handle("w2e.dll", &h) == 0 && w2_handle("w2-apihost.dll", &h) == 0;
    w2_say(ok ? "win: fwd ok" : "win: fwd FAIL", 0, 0);
    return ok ? 0 : 1;
}
