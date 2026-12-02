/* W2 test DLLs cyc1 and cyc2 import each other (a dependency cycle). */
#include "w2lib.h"
__declspec(dllimport) int x_value(void);
int y_value(void) { return x_value() + 1; }
W2_DLLMAIN("w2cyc2")
