/* A DLL the test program loads lazily (/delayload). Our own code. */
__declspec(dllexport) int dd_value(void) { return 7; }

int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reason; (void)reserved;
    return 1;
}
