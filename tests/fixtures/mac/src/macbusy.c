/* M1 boot test: the mac pack can't be removed while a Mach-O process
 * exists. Spawns the Mach-O hello (it holds the Darwin personality until
 * it is reaped), tries to remove the pack (must be refused), reaps the
 * child, then removes the pack (must work). Our own code. */
#include "c2o.h"

static long remove_mac(void) { return sys_pack_remove("mac", 3); }

int main(void) {
    static const char *const av[] = { "hello", 0 };
    long pid = spawnv("/packs/mac/test/hello", av);
    if (pid <= 0) {
        print("macbusy: FAIL spawn ");
        print_num(pid);
        print("\n");
        return 1;
    }
    long r = remove_mac();
    print(r == C2O_EBUSY ? "macbusy: remove refused while a Mach-O process exists\n"
                         : "macbusy: FAIL remove while in use\n");
    int st = -1;
    if (sys_wait(pid, &st, 0) != pid || st != 0) {
        print("macbusy: FAIL child status ");
        print_num(st);
        print("\n");
        return 1;
    }
    r = remove_mac();
    print(r == 0 ? "macbusy: removed once the Mach-O process was reaped\n" : "macbusy: FAIL final remove\n");
    return r == 0 ? 0 : 1;
}
