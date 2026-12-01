/* The device file system (K6) and the kernel's file system start-up. Our
 * own code. devfs is one read-only directory of static device vnodes;
 * for now only "console" (the terminal, tty.h). Its reads and writes run
 * without vfs_lock, since a console read blocks until someone types. */
#include "c2o_abi.h"
#include "kernel.h"
#include "pmm.h"
#include "tty.h"
#include "vfs.h"

static long con_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v; (void)off;
    return tty_read(io, n);
}
static long con_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v; (void)off;
    return tty_write(io, n);
}
static void dev_stat(struct vnode *v, struct c2o_stat *st);
static const struct vnode_ops console_ops = {
    .flags = VOPS_UNLOCKED_IO, .read = con_read, .write = con_write, .stat = dev_stat,
};

static struct dev { const char *name; struct vnode v; } devs[] = {
    { "console", { &console_ops, 1, C2O_T_DEV } },
};
#define NDEV (sizeof devs / sizeof devs[0])

static void dev_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = (uint32_t)v->type;
    st->nlink = 1;
    st->ino = v->type == C2O_T_DIR ? 1 : 2 + (uint64_t)(((uintptr_t)v - (uintptr_t)&devs[0].v) / sizeof devs[0]);
}

static int dir_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    (void)dir;
    for (unsigned i = 0; i < NDEV; i++)
        if (strlen(devs[i].name) == len && !memcmp(devs[i].name, name, len)) {
            vnode_get(&devs[i].v);
            *out = &devs[i].v;
            return 0;
        }
    return C2O_ENOENT;
}

static int dir_readdir(struct vnode *dir, uint64_t index, struct c2o_dirent *e) {
    (void)dir;
    if (index >= NDEV) return 0;
    e->type = C2O_T_DEV;
    e->name_len = (uint32_t)strlen(devs[index].name);
    memcpy(e->name, devs[index].name, e->name_len + 1);
    return 1;
}

static const struct vnode_ops dir_ops = { .lookup = dir_lookup, .readdir = dir_readdir, .stat = dev_stat };
static struct vnode dev_root = { &dir_ops, 1, C2O_T_DIR };

/* The archive tools/mkinitfs.py built, embedded by initfs_blob.S. */
extern const uint8_t initfs_start[], initfs_end[];

void vfs_init(void) {
    uint64_t free0 = pmm_free_pages();
    struct vnode *root = ramfs_new();
    if (!root || vfs_mount("/", root)) panic("vfs: can't mount the root ramfs");
    uint64_t bytes;
    int n = initfs_unpack(initfs_start, (size_t)(initfs_end - initfs_start), "/", &bytes);
    if (n < 0) panic("vfs: the initfs archive is damaged (%d)", n);
    int r = vfs_mount("/dev", &dev_root);
    if (r) panic("vfs: can't mount devfs at /dev (%d)", r);
    kprintf("c2o: vfs: ramfs at /, %d entries from the initfs (%lu KiB in %lu pages), devfs at /dev\n", n,
            (unsigned long)(bytes / 1024), (unsigned long)(free0 - pmm_free_pages()));
}
