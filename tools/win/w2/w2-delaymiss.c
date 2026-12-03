/* W2: a delay-loaded DLL that isn't there: the program runs until the
 * first call, then ends with STATUS_DLL_NOT_FOUND. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int m_value(void);
int main(void) {
    w2_say("win: delaymiss before", 0, 0);
    int v = m_value();
    w2_say("win: delaymiss FAIL: the call returned", 0, 0);
    return v;
}
