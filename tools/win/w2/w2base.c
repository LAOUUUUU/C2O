/* W2 test DLL linked at 0x140000000, the programs' own base: it must be
 * relocated, and its pointers must follow. Our own code. */
#include "w2lib.h"
extern char __ImageBase;
static int bv = 3;
static int *volatile bp = &bv;
uint64_t base_where(void) { return (uint64_t)(uintptr_t)&__ImageBase; }
int base_ok(void) { return bp == &bv && *bp == 3 && base_where() != 0x140000000ull; }
W2_DLLMAIN("w2base")
