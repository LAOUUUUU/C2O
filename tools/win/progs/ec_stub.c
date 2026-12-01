/* ARM64EC code calls through __os_arm64x_dispatch_ret, which Windows' own
 * libraries normally define. Our hybrid test DLL only has to link and be
 * parsed, never run, so a null pointer will do. Our own code. */
void *__os_arm64x_dispatch_ret = 0;
