/* W2 test DLL: hosts our test API set contract ext-c2o-w2test-l1-1.
 * Our own code. */
#include "w2lib.h"
int h_value(void) { return 8; }
W2_DLLMAIN("w2-apihost")
