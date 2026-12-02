/* W2: a DLL linked at the program's own base must be moved. */
#include "w2lib.h"
__declspec(dllimport) int base_ok(void);
__declspec(dllimport) uint64_t base_where(void);
int main(void) {
    struct w2_line l = { .n = 0 };
    w2_add(&l, base_ok() ? "win: base ok, dll moved" : "win: base FAIL at ");
    if (!base_ok()) w2_num(&l, base_where());
    w2_emit(&l);
    return base_ok() ? 0 : 1;
}
