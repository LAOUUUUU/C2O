/* umount DIR...: make a mount's changes durable and take it away (disk
 * lane D6). Refused while a file in it is open or something is mounted
 * below it. Exit status 0 if every one went, else 1. Our own code. */
#include "mounts.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        print("usage: umount DIR...\n");
        return 1;
    }
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        long r = sys_umount(argv[i], strlen(argv[i]), 0);
        print("umount: ");
        print(argv[i]);
        if (r) {
            print(": ");
            print(mt_err(r));
            bad = 1;
        }
        print("\n");
    }
    return bad;
}
