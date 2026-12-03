/* The delay-load helper lld-link's /delayload thunks call: our ntdll does
 * the work (C2oLdrResolveDelayImport loads the DLL once, fills this slot
 * and returns the address the thunk jumps to). Microsoft's delayimp.lib is
 * not available to us. The descriptor layout is from "Understand the delay
 * load helper function" and the PE Format page. Our own code. */
extern char __ImageBase;
__declspec(dllimport) void *C2oLdrResolveDelayImport(unsigned long long image_base, const void *descriptor,
                                                     void **slot);

void *__delayLoadHelper2(const void *descriptor, void **iat_slot) {
    return C2oLdrResolveDelayImport((unsigned long long)&__ImageBase, descriptor, iat_slot);
}
