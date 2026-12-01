/* A placeholder delay-load helper so test programs with /delayload link
 * (Microsoft's delayimp.lib is not available to us, and lld-link expects
 * __delayLoadHelper2). W0 only parses delay-load tables; the real helper,
 * which loads the DLL and fills the slot, comes with the loader (W2).
 * Our own code. */
void *__delayLoadHelper2(const void *descriptor, void **iat_slot) {
    (void)descriptor; (void)iat_slot;
    __builtin_trap();
}
