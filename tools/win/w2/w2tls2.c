/* W2 test DLL with TLS loaded at run time (dynamic TLS). Our own code. */
#include "w2lib.h"
__declspec(thread) int t2_val = 99;
int t2_get(void) { return t2_val++; }
W2_DLLMAIN("w2tls2")
