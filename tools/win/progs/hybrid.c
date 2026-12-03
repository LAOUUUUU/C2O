/* One DLL source built two ways: as ARM64EC (lld-link writes machine
 * 0x8664 for it, so our parser must refuse it) and as ARM64X (ARM64 plus
 * ARM64EC code in one image, machine 0xAA64, which we load as plain
 * ARM64). Our own code. */
int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) {
    (void)module; (void)reason; (void)reserved;
    return 1;
}
__declspec(dllexport) int hy_inc(int x) { return x + 1; }
