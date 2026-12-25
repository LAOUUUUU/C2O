/* The device file system (K6) and the kernel's file system start-up. Our
 * own code. devfs is one read-only directory of device vnodes: "console"
 * (the terminal, tty.h), and since G5 nodes drivers add at boot
 * (devfs_add: /dev/display0, /dev/input/N), with one level of
 * subdirectory. Its reads and writes run without vfs_lock, since a console
 * read blocks until someone types. The tables only grow, and only at boot
 * before init runs, so lookups and readdir (under vfs_lock) never see
 * them change. */
#include "c2o_abi.h"
#include "kernel.h"
#include "pmm.h"
#include "tty.h"
#include "vfs.h"
#include "vm.h"

static long con_read(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v; (void)off;
    return tty_read(io, n);
}
static long con_write(struct vnode *v, uint64_t off, const struct iobuf *io, size_t n) {
    (void)v; (void)off;
    return tty_write(io, n);
}
static long con_devctl(struct vnode *v, uint32_t op, const struct iobuf *io, uint64_t len) {
    (void)v;
    return tty_devctl(op, io, len);
}
static unsigned con_ready(struct vnode *v, struct waitq **q) {
    (void)v;
    return tty_ready(q);
}
static void dev_stat(struct vnode *v, struct c2o_stat *st);
static const struct vnode_ops console_ops = {
    .flags = VOPS_UNLOCKED_IO, .read = con_read, .write = con_write, .stat = dev_stat,
    .ready = con_ready, .devctl = con_devctl,
};

static struct dev { const char *name; struct vnode v; } devs[] = {
    /* U1: whoever opens it reads what anyone types there. A login's programs
     * get theirs handed down open. */
    { "console", { &console_ops, 1, C2O_T_DEV, C2O_PRIV_DEVICES } },
};
#define NDEV (sizeof devs / sizeof devs[0])

/* G5: nodes added by drivers, and their subdirectories. */
#define DEVFS_NODES 32
#define DEVFS_DIRS 4
#define DEVFS_NAME 16                /* with the NUL */
#define ROOT (-1)
static struct node { char name[DEVFS_NAME]; struct vnode *v; int dir; } nodes[DEVFS_NODES];
static int nnodes;
static struct sdir { char name[DEVFS_NAME]; struct vnode v; } dirs[DEVFS_DIRS];
static int ndirs;

#define INO_DIRS 100
#define INO_NODES 200

static int dir_index(const struct vnode *v) {
    for (int i = 0; i < ndirs; i++)
        if (v == &dirs[i].v) return i;
    return ROOT;
}

static void dev_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = (uint32_t)v->type;
    st->nlink = 1;
    if (v->type == C2O_T_DIR) {
        int d = dir_index(v);
        st->ino = d == ROOT ? 1 : INO_DIRS + (uint64_t)d;
    } else {
        st->ino = 2 + (uint64_t)(((uintptr_t)v - (uintptr_t)&devs[0].v) / sizeof devs[0]);
    }
}

uint64_t devfs_ino(const struct vnode *v) {
    for (int i = 0; i < nnodes; i++)
        if (nodes[i].v == v) return INO_NODES + (uint64_t)i;
    return 0;
}

static int same(const char *a, const char *name, size_t len) { return strlen(a) == len && !memcmp(a, name, len); }

static int dir_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out) {
    int d = dir_index(dir);
    struct vnode *v = 0;
    if (d == ROOT)
        for (unsigned i = 0; i < NDEV && !v; i++)
            if (same(devs[i].name, name, len)) v = &devs[i].v;
    for (int i = 0; i < nnodes && !v; i++)
        if (nodes[i].dir == d && same(nodes[i].name, name, len)) v = nodes[i].v;
    if (d == ROOT)
        for (int i = 0; i < ndirs && !v; i++)
            if (same(dirs[i].name, name, len)) v = &dirs[i].v;
    if (!v) return C2O_ENOENT;
    vnode_get(v);
    *out = v;
    return 0;
}

static int entry(struct c2o_dirent *e, const char *name, int type) {
    e->type = (uint32_t)type;
    e->name_len = (uint32_t)strlen(name);
    memcpy(e->name, name, e->name_len + 1);
    return 1;
}

/* The root: the console, the nodes in it, then the subdirectories. */
static int dir_readdir(struct vnode *dir, uint64_t index, struct c2o_dirent *e) {
    int d = dir_index(dir);
    if (d == ROOT) {
        if (index < NDEV) return entry(e, devs[index].name, C2O_T_DEV);
        index -= NDEV;
    }
    for (int i = 0; i < nnodes; i++)
        if (nodes[i].dir == d && index-- == 0) return entry(e, nodes[i].name, nodes[i].v->type);
    if (d == ROOT && index < (uint64_t)ndirs) return entry(e, dirs[index].name, C2O_T_DIR);
    return 0;
}

/* D6: what the directories are for the mount table (as vfs_statfs says
 * of any node without statfs). */
static void dir_statfs(struct vnode *v, struct c2o_statfs *st) {
    (void)v;
    st->kind = C2O_FSK_DEV;
    st->name_max = C2O_NAME_MAX;
}

static const struct vnode_ops dir_ops = { .lookup = dir_lookup, .readdir = dir_readdir, .stat = dev_stat,
                                          .statfs = dir_statfs };
static struct vnode dev_root = { &dir_ops, 1, C2O_T_DIR, 0 };

static int name_ok(const char *n) {
    size_t len = strlen(n);
    if (!len || len >= DEVFS_NAME) return 0;
    for (size_t i = 0; i < len; i++)
        if (n[i] == '/') return 0;
    return 1;
}

/* Is name taken in directory d (ROOT, or a subdirectory)? */
static int taken(int d, const char *name) {
    struct vnode *v;
    size_t len = strlen(name);
    if (dir_lookup(d == ROOT ? &dev_root : &dirs[d].v, name, len, &v)) return 0;
    v->refs--;                       /* only looked; boot, no vfs_lock needed for devfs's own nodes */
    return 1;
}

int devfs_add(const char *dir, const char *name, struct vnode *v) {
    if (!v || !name || !name_ok(name) || (dir && !name_ok(dir))) return C2O_EINVAL;
    int d = ROOT;
    if (dir) {
        for (int i = 0; i < ndirs; i++)
            if (!strcmp(dirs[i].name, dir)) d = i;
        if (d == ROOT) {
            if (taken(ROOT, dir)) return C2O_EEXIST;
            if (ndirs == DEVFS_DIRS || nnodes == DEVFS_NODES) return C2O_ENOSPC;
            memcpy(dirs[ndirs].name, dir, strlen(dir) + 1);
            dirs[ndirs].v = (struct vnode){ &dir_ops, 1, C2O_T_DIR, 0 };
            d = ndirs++;
        }
    }
    if (taken(d, name)) return C2O_EEXIST;
    if (nnodes == DEVFS_NODES) return C2O_ENOSPC;
    memcpy(nodes[nnodes].name, name, strlen(name) + 1);
    nodes[nnodes].v = v;
    nodes[nnodes].dir = d;
    nnodes++;
    return 0;
}

/* The archive tools/mkinitfs.py built, embedded by initfs_blob.S. */
extern uint8_t initfs_start[], initfs_end[], initfs_pages_end[];

/* The archive's pages go back as its files are unpacked: a small machine
 * never has to hold everything twice. */
static uint8_t *archive_kept = initfs_start;
static uint64_t archive_back;                       /* pages */
static void archive_passed(const void *upto) {
    uint64_t n = (uint64_t)((const uint8_t *)upto - archive_kept) & ~(uint64_t)(PAGE_SIZE - 1);
    if (!n) return;
    archive_back += pmm_give(virt_to_phys((uint64_t)(uintptr_t)archive_kept), n);
    archive_kept += n;
}

void vfs_init(void) {
    uint64_t free0 = pmm_free_pages();
    struct vnode *root = ramfs_new();
    if (!root || vfs_mount("/", root)) panic("vfs: can't mount the root ramfs");
    uint64_t bytes;
    int n = initfs_unpack(initfs_start, (size_t)(initfs_end - initfs_start), "/", &bytes, archive_passed);
    if (n < 0) panic("vfs: the initfs archive is damaged (%d)", n);
    archive_passed(initfs_pages_end);               /* its last page */
    uint64_t used = free0 + archive_back - pmm_free_pages();
    int r = vfs_mount("/dev", &dev_root);
    if (r) panic("vfs: can't mount devfs at /dev (%d)", r);
    if (devfs_add(0, "mounts", &vfs_mounts_node)) panic("vfs: no /dev/mounts");
    kprintf("c2o: vfs: ramfs at /, %d entries from the initfs (%lu KiB in %lu pages), devfs at /dev\n"
            "c2o: vfs: %lu KiB of the kernel image given back\n", n,
            (unsigned long)(bytes / 1024), (unsigned long)used,
            (unsigned long)(archive_back * PAGE_SIZE / 1024));
}
