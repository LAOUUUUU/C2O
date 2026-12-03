/* W2 test DLL a: the top of the diamond, imports b and c. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int b_value(void);
__declspec(dllimport) int c_value(void);
int a_value(void) { return b_value() + c_value(); }
W2_DLLMAIN("w2a")
