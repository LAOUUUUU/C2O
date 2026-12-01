/* A test DLL for the PE parser: named exports, an ordinal-only export, data,
 * a forwarder (in testdll.def), a DLL entry point and relocated data.
 * Our own code. */
int td_counter = 41;
int *td_counter_ptr = &td_counter;          /* a DIR64 relocation */

__declspec(dllexport) int td_add(int a, int b) { return a + b; }
int td_mul(int a, int b) { return a * b; }     /* exported by ordinal only (.def) */
int td_neg(int a) { return -a; }

int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reason; (void)reserved;
    return 1;
}
