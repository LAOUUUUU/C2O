/* sync: every file system's changes made durable (disk lane D6). Our own
 * code. */
#include "c2o.h"

int main(void) {
    long r = sys_sync();
    if (r) {
        print("sync: error ");
        print_num(r);
        print("\n");
        return 1;
    }
    return 0;
}
