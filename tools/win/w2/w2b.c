/* W2 test DLL b: imports d. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int d_value(void);
int b_value(void) { return d_value() + 10; }
W2_DLLMAIN("w2b")
