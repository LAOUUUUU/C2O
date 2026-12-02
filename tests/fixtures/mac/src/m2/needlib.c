/* M2 refusal fixture: needs a library C2O's Mac pack doesn't have (libz,
 * linked with -lz). dyld stops the launch and names it. Our own code. */
#include <stdio.h>
const char *zlibVersion(void);

int main(void) {
    printf("needlib: zlib %s\n", zlibVersion());
    return 0;
}
