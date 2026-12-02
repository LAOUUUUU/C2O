/* W2 test DLL whose DllMain refuses DLL_PROCESS_ATTACH. Our own code. */
#include "w2lib.h"
int fail_value(void) { return 1; }
int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) {
    (void)module;
    w2_dllmain("w2fail", reason, reserved);
    return reason != 1;
}
