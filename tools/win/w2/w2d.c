/* W2 test DLL d: the leaf of the diamond (a -> b, c -> d). A named export,
 * an ordinal-only one (@5), data and a relocated pointer. Our own code. */
#include "w2lib.h"
int d_counter = 40;
int *d_ptr = &d_counter;
int d_value(void) { return *d_ptr == 40 ? 4 : 1000; }
int d_ord(void) { return 5; }
W2_DLLMAIN("w2d")
