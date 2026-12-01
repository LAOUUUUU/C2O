/* W1: a 512 KiB stack frame, probed page by page by __chkstk: the main
 * stack is sized from the program's header (1 MiB), not K5's 64 KiB. The
 * frame is handed to another function, so the compiler can't shrink it
 * (it did shrink a volatile array with constant indexes). Our own code. */
#include "w1lib.h"

#define FRAME (512 * 1024)

/* Write every page of the frame, then read them all back. */
__attribute__((noinline)) static int fill(char *p, unsigned n, int x) {
    for (unsigned i = 0; i < n; i += 4096) p[i] = (char)(x + (int)((i >> 12) & 63));
    p[n - 1] = (char)x;
    int sum = 0;
    for (unsigned i = 0; i < n; i += 4096) sum += p[i] - (int)((i >> 12) & 63);
    return sum + p[n - 1];
}

__attribute__((noinline)) static int deep(int x) {
    char frame[FRAME];
    return fill(frame, FRAME, x);
}

int main(void) {
    if (deep(1) != FRAME / 4096 + 1) { w1_print("win: stack FAIL\n"); return 1; }
    w1_print("win: stack ok\n");
    return 0;
}
