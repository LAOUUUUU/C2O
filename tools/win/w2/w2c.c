/* W2 test DLL c: imports d. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int d_value(void);
int c_value(void) { return d_value() + 20; }
W2_DLLMAIN("w2c")
