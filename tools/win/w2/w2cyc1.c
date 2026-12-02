/* W2 test DLLs cyc1 and cyc2 import each other (a dependency cycle). */
#include "w2lib.h"
__declspec(dllimport) int y_value(void);
int x_value(void) { return 1; }
int x_calls_y(void) { return y_value() + 1; }
W2_DLLMAIN("w2cyc1")
