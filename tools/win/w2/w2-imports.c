/* W2 refusals: a program whose static imports can't be satisfied (built
 * several ways: a missing DLL, a missing name, a missing ordinal, a DLL
 * whose DllMain fails, a damaged DLL, an API set with no host). ntdll must
 * report it and end the program before main. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int IMPORT(void);
int main(void) {
    w2_say("win: imports FAIL: main ran", 0, 0);
    return IMPORT();
}
