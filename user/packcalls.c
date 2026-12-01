/* The pack system calls with bad arguments (K7): unmapped and kernel
 * pointers, max 0 and over the limit, names that aren't names, paths that
 * aren't packs. Exits 0 if every answer is right. Our own code. */
#include "c2o.h"

static void expect(const char *what, long got, long want) {
    if (got != want) fail("packcalls", what, got);
}

int main(void) {
    static struct c2o_packinfo info[40];
    long n = sys_pack_list(info, 40);                       /* over PACK_MAX: capped */
    if (n < 0) fail("packcalls", "list", n);
    expect("list max 0", sys_pack_list(0, 0), n);           /* just the count */
    expect("list, a huge max", sys_pack_list(info, 1L << 40), n);   /* capped, not refused */
    expect("list to an unmapped pointer", sys_pack_list((struct c2o_packinfo *)0x10, 1), C2O_EFAULT);
    expect("list to the kernel", sys_pack_list((struct c2o_packinfo *)0xffff000040200000ull, 1), C2O_EFAULT);
    expect("list to read-only text", sys_pack_list((struct c2o_packinfo *)(uintptr_t)main, 1), C2O_EFAULT);
    expect("install, unmapped path", sys_pack_install((const char *)0x10, 5), C2O_EFAULT);
    expect("install, empty path", sys_pack_install("x", 0), C2O_EINVAL);
    expect("install, NUL inside", sys_pack_install("/bin\0sh", 7), C2O_EINVAL);
    expect("install, not a pack", sys_pack_install(P("/bin/hello")), C2O_EBADPACK);
    expect("install, missing", sys_pack_install(P("/nope.c2pack")), C2O_ENOENT);
    expect("remove, unmapped name", sys_pack_remove((const char *)0x10, 3), C2O_EFAULT);
    expect("remove, empty name", sys_pack_remove("x", 0), C2O_EINVAL);
    expect("remove, long name", sys_pack_remove(P("a-name-much-longer-than-any-pack-name-can-be")), C2O_ENOENT);
    expect("remove, unknown", sys_pack_remove(P("nope")), C2O_ENOENT);
    expect("remove, a path", sys_pack_remove(P("../etc")), C2O_ENOENT);
    print("packcalls: bad arguments refused\n");
    return 0;
}
