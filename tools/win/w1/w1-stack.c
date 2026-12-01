/* W1: a 512 KiB stack frame, probed page by page by __chkstk: the main
 * stack is sized from the program's header (1 MiB), not K5's 64 KiB.
 * Our own code. */
#include "w1lib.h"

__attribute__((noinline)) static int deep(int x) {
    volatile char frame[512 * 1024];
    frame[0] = (char)x;
    frame[sizeof frame - 1] = (char)(x + 1);
    return frame[0] + frame[sizeof frame - 1];
}

int main(void) {
    if (deep(3) != 7) { w1_print("win: stack FAIL\n"); return 1; }
    w1_print("win: stack ok\n");
    return 0;
}
