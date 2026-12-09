/* mount: show the mounts, or mount a disk's file system (disk lane D6).
 *   mount                       every mount (from /dev/mounts)
 *   mount [-r] DEVICE DIR       DEVICE's c2fs volume on the existing
 *                               directory DIR (-r: read-only)
 * Exit status 0 on success, 1 on an error. Our own code. */
#include "mounts.h"

static struct mt_entry tab[MT_MAX];

int main(int argc, char **argv) {
    if (argc == 1) {
        long n = mt_read(tab, MT_MAX);
        if (n < 0) {
            print("mount: /dev/mounts: ");
            print(mt_err(n));
            print("\n");
            return 1;
        }
        for (long i = 0; i < n; i++) {
            print(tab[i].source);
            print(" on ");
            print(tab[i].path);
            print(" (");
            print(tab[i].kind);
            print(", ");
            print(tab[i].opts);
            print(")\n");
        }
        return 0;
    }
    int ro = argc == 4 && !strcmp(argv[1], "-r");
    if (argc != 3 + ro || argv[1 + ro][0] == '-') {
        print("usage: mount | mount [-r] DEVICE DIR\n");
        return 1;
    }
    const char *dev = argv[1 + ro], *dir = argv[2 + ro];
    long r = sys_mount(dev, strlen(dev), dir, strlen(dir), C2O_FSK_C2FS, ro ? C2O_MOUNT_RDONLY : 0);
    if (r) {
        print("mount: ");
        print(dev);
        print(" on ");
        print(dir);
        print(": ");
        print(mt_err(r));
        print("\n");
        return 1;
    }
    print("mount: ");
    print(dev);
    print(" on ");
    print(dir);
    print(ro ? " (read-only)\n" : "\n");
    return 0;
}
