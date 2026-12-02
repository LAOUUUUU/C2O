/* W2 test DLL kept in a sub-folder: found only through added directories.
 * Our own code. */
#include "w2lib.h"
int s_value(void) { return 6; }
W2_DLLMAIN("w2sub")
