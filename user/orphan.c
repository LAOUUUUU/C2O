/* Orphans. Our own code.
 *   orphan 1  start three spin 100 children and end at once: they become
 *             init's children
 *   orphan 0  a stand-in init for the boot test: start "orphan 1", then
 *             wait for any child until there are none: 4 must end */
#include "c2o.h"

#define N "orphan"

int main(int argc, char **argv) {
    long mode = arg_num(argc, argv), r;
    if (mode == 1) {
        for (int i = 0; i < 3; i++) {
            const char *a[] = { "spin", "100", 0 };
            if ((r = spawnv("/bin/spin", a)) <= 0) fail(N, "spawn spin", r);
        }
        return 0;
    }
    sys_sleep_ms(20);                 /* the kernel names us init first */
    const char *a[] = { "orphan", "1", 0 };
    if ((r = spawnv("/bin/orphan", a)) <= 0) fail(N, "spawn orphan 1", r);
    int n = 0, st;
    while ((r = sys_wait(-1, &st, 0)) > 0) {
        if (st) fail(N, "a child failed", st);
        n++;
    }
    if (r != C2O_ECHILD || n != 4) fail(N, "reaped", n);
    print("c2o: user: orphan: reaped my child and its 3 orphans\n");
    return 0;
}
