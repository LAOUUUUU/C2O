/* Reads typed lines from fd 0 (the boot test types them) and checks the
 * line discipline's results. Our own code. */
#include "c2o.h"

#define N "ttytest"

static void expect(const char *want, long t0) {
    char buf[300];
    long r = sys_read(0, buf, sizeof buf);
    size_t n = strlen(want);
    if (t0 >= 0 && sys_clock_ms() - t0 < 50) fail(N, "first read didn't wait", sys_clock_ms() - t0);
    if (r != (long)n || memcmp(buf, want, n)) {
        print("c2o: user: ttytest: got ");
        print_num(r);
        print(" bytes\n");
        fail(N, want, r);
    }
}

int main(void) {
    long t0 = sys_clock_ms();
    expect("hello\n", t0);
    expect("abc\n", -1);
    expect("ok\n", -1);
    expect("part", -1);
    expect("", -1);                 /* Ctrl-D on an empty line */
    expect("after\n", -1);
    print("c2o: user: ttytest ok\n");
    return 0;
}
