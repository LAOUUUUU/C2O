/* hub: install, remove and list C2O support packs (K7). Our own code.
 *   hub list               every pack this boot knows
 *   hub install FILE       check FILE against the kernel's keys and install it
 *   hub remove NAME        remove an installed pack
 * Downloading packs from getc2o.com comes with networking; the GUI Hub
 * with the window server. Exit status 0 on success, 1 on an error. */
#include "c2o.h"

static void say_error(const char *what, long r) {
    print("hub: ");
    print(what);
    print(": ");
    switch (r) {
    case C2O_ESIG: print("not signed by a key this system trusts"); break;
    case C2O_EBADPACK: print("not a valid pack (or its module was refused)"); break;
    case C2O_ESTALE: print("this pack or a newer one was installed before (no going back)"); break;
    case C2O_EEXIST: print("already installed (remove it first)"); break;
    case C2O_ENOENT: print("not found, or a pack it needs isn't installed"); break;
    case C2O_EBUSY: print("in use (a program uses it, another pack needs it, or a module of that name is loaded)"); break;
    case C2O_E2BIG: print("too big"); break;
    case C2O_ENOMEM: case C2O_ENOSPC: print("out of memory"); break;
    default: print("error "); print_num(r); break;
    }
    print("\n");
}

static int list(void) {
    static struct c2o_packinfo info[32];
    long n = sys_pack_list(info, 32);
    if (n < 0) {
        say_error("list", n);
        return 1;
    }
    int shown = 0;
    for (long i = 0; i < n && i < 32; i++) {
        if (!info[i].installed) continue;
        print(info[i].name);
        print(" ");
        print(info[i].version);
        print(" (serial ");
        print_num((long)info[i].serial);
        print(", ");
        print_num(info[i].nfiles);
        print(info[i].nfiles == 1 ? " file" : " files");
        if (info[i].module) print(", kernel module loaded");
        print(")\n");
        shown++;
    }
    if (!shown) print("hub: no packs installed\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "list") == 0) return list();
    if (argc == 3 && strcmp(argv[1], "install") == 0) {
        long r = sys_pack_install(argv[2], strlen(argv[2]));
        if (r) {
            say_error(argv[2], r);
            return 1;
        }
        print("hub: installed ");
        print(argv[2]);
        print("\n");
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "remove") == 0) {
        long r = sys_pack_remove(argv[2], strlen(argv[2]));
        if (r) {
            say_error(argv[2], r);
            return 1;
        }
        print("hub: removed ");
        print(argv[2]);
        print("\n");
        return 0;
    }
    print("usage: hub list | hub install FILE | hub remove NAME\n");
    return 1;
}
