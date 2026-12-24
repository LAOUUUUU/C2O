/* Host tests for G5's VFS and devfs parts (decision 025): the optional
 * open/close/devctl vnode hooks (kernel/fs/vfs.c) and device nodes that
 * drivers add to devfs after boot, with one level of subdirectory
 * (kernel/fs/devfs.c: /dev/display0, /dev/input/N). An exclusive fake
 * device refuses a second open; close runs once, for the last reference,
 * outside the VFS lock; a refused open leaves no reference behind.
 * The real kernel heap and page allocator over a malloc'd arena, ASan and
 * UBSan. Our own code. */
#include "check.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "pmm.h"
#include "vfs.h"

#define MiB (1024ull * 1024)
#define S(p) (p), strlen(p)

/* K10: the VFS asks for the caller's view (overlays) and file times. */
const void *vfs_view(void) { return 0; }
const struct cred *vfs_cred(void) { return 0; }
int64_t clock_file_ns(void) { return 0; }

void panic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    abort();
}
int kprintf(const char *fmt, ...) {
    (void)fmt;
    return 0;
}
static int lock_depth;
void kmutex_lock(struct kmutex *m) {
    CHECK(!m->locked);
    m->locked = 1;
    lock_depth++;
}
void kmutex_unlock(struct kmutex *m) {
    CHECK(m->locked);
    m->locked = 0;
    lock_depth--;
}
int kmutex_held(const struct kmutex *m) { return m->locked; }
/* What vfs_init needs besides the VFS: the terminal (the initfs is
 * tests/host/g5/initfs_dev.S). */
long tty_read(const struct iobuf *io, size_t n) { (void)io; (void)n; return 0; }
long tty_write(const struct iobuf *io, size_t n) { (void)io; return (long)n; }
static int fronts;
long tty_devctl(uint32_t op, const struct iobuf *io, uint64_t len) {
    (void)io; (void)len;
    if (op != C2O_DEVCTL_TTY_FOREGROUND) return C2O_ENOSYS;
    fronts++;
    return 0;
}
unsigned tty_ready(struct waitq **q) { *q = 0; return C2O_WAIT_WRITE; }

/* ---- An exclusive fake device ---- */
static int opens, closes, busy, refuse_with, devctls, last_op;
static unsigned last_flags;
static uint64_t last_len;
static int fk_open(struct vnode *v, unsigned flags) {
    (void)v;
    CHECK(lock_depth == 0);              /* hooks run outside the VFS lock */
    if (refuse_with) return refuse_with;
    if (busy) return C2O_EBUSY;
    busy = 1;
    opens++;
    last_flags = flags;
    return 0;
}
static void fk_close(struct vnode *v) {
    (void)v;
    CHECK(lock_depth == 0);
    CHECK(busy);
    busy = 0;
    closes++;
}
static long fk_devctl(struct vnode *v, uint32_t op, const struct iobuf *io, uint64_t len) {
    (void)v; (void)io;
    CHECK(lock_depth == 0);
    devctls++;
    last_op = (int)op;
    last_len = len;
    return 7;
}
static void fk_stat(struct vnode *v, struct c2o_stat *st) {
    st->type = (uint32_t)v->type;
    st->ino = devfs_ino(v);
}
static const struct vnode_ops fake_ops = { .flags = VOPS_UNLOCKED_IO, .stat = fk_stat, .open = fk_open,
                                           .close = fk_close, .devctl = fk_devctl };
static struct vnode fake = { &fake_ops, 1, C2O_T_DEV, 0 };
static const struct vnode_ops plain_ops = { .flags = VOPS_UNLOCKED_IO, .stat = fk_stat };
static struct vnode in0 = { &plain_ops, 1, C2O_T_DEV, 0 }, in1 = { &plain_ops, 1, C2O_T_DEV, 0 },
                    extra[40], dev_unknown;

static int names(const char *dir, char *out, size_t cap) {
    struct file *f;
    if (vfs_open("/", S(dir), C2O_O_READ, &f)) return -1;
    struct c2o_dirent e;
    int n = 0;
    out[0] = 0;
    while (vfs_readdir(f, &e) == 1) {
        if (n++) strncat(out, " ", cap - strlen(out) - 1);
        strncat(out, e.name, cap - strlen(out) - 1);
        CHECK(e.type == C2O_T_DEV || e.type == C2O_T_DIR || (e.type == C2O_T_FILE && !strcmp(e.name, "mounts")));
    }
    vfs_close(f);
    return n;
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 32 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 32 * MiB } };
    CHECK(pmm_init(ram, 1, 0, 0, 0, ~0ull) == 0);
    vfs_init();

    /* ---- devfs: nodes added after boot ---- */
    CHECK(devfs_add(0, "display0", &fake) == 0);
    CHECK(devfs_add("input", "0", &in0) == 0);
    CHECK(devfs_add("input", "1", &in1) == 0);
    CHECK(devfs_add(0, "display0", &in0) == C2O_EEXIST);
    CHECK(devfs_add("input", "1", &in0) == C2O_EEXIST);
    CHECK(devfs_add(0, "input", &in0) == C2O_EEXIST);          /* the directory's name */
    CHECK(devfs_add(0, "console", &in0) == C2O_EEXIST);
    CHECK(devfs_add(0, "", &in0) == C2O_EINVAL);
    CHECK(devfs_add(0, "a/b", &in0) == C2O_EINVAL);
    CHECK(devfs_add(0, "0123456789abcdef", &in0) == C2O_EINVAL); /* 16 bytes: too long */
    CHECK(devfs_add("a/b", "x", &in0) == C2O_EINVAL);
    CHECK(devfs_add(0, "x", 0) == C2O_EINVAL);
    char buf[512];
    CHECK(names("/dev", buf, sizeof buf) == 4);
    CHECK_STR(buf, "console mounts display0 input");
    /* D6: the mount table as text, its size what a read gives. */
    {
        void *t;
        size_t len;
        CHECK(vfs_read_file("/", S("/dev/mounts"), 4096, &t, &len) == 0);
        CHECK(len == 29 && !memcmp(t, "/ ram ram rw\n/dev dev dev rw\n", 29));
        kfree(t);
        struct c2o_stat ms;
        CHECK(vfs_stat("/", S("/dev/mounts"), &ms) == 0 && ms.type == C2O_T_FILE && ms.size == 29);
    }
    CHECK(names("/dev/input", buf, sizeof buf) == 2);
    CHECK_STR(buf, "0 1");
    struct c2o_stat st;
    CHECK(vfs_stat("/", S("/dev/input"), &st) == 0 && st.type == C2O_T_DIR);
    CHECK(vfs_stat("/", S("/dev/input/1"), &st) == 0 && st.type == C2O_T_DEV);
    CHECK(vfs_stat("/", S("/dev/input/2"), &st) == C2O_ENOENT);
    CHECK(vfs_stat("/", S("/dev/0"), &st) == C2O_ENOENT);          /* only in its directory */
    CHECK(vfs_stat("/", S("/dev/input/display0"), &st) == C2O_ENOENT);
    CHECK(vfs_stat("/", S("/dev/display0"), &st) == 0 && st.type == C2O_T_DEV);
    uint64_t ino_a, ino_b;
    vfs_stat("/", S("/dev/input/0"), &st);
    ino_a = st.ino;
    vfs_stat("/", S("/dev/input/1"), &st);
    ino_b = st.ino;
    CHECK(ino_a >= 200 && ino_b >= 200 && ino_a != ino_b);
    CHECK(devfs_ino(&fake) != 0 && devfs_ino(&dev_unknown) == 0);
    struct file *f, *g;
    CHECK(vfs_open("/", S("/dev/input"), C2O_O_WRITE, &f) == C2O_EISDIR);
    /* A table that fills up says so. */
    int added = 0, r = 0;
    for (int i = 0; i < 40; i++) {
        char n[8];
        snprintf(n, sizeof n, "x%d", i);
        extra[i] = (struct vnode){ &plain_ops, 1, C2O_T_DEV, 0 };
        if ((r = devfs_add("more", n, &extra[i])) != 0) break;
        added++;
    }
    CHECK(r == C2O_ENOSPC && added >= 16);

    /* ---- open/close hooks: an exclusive device ---- */
    CHECK(vfs_open("/", S("/dev/display0"), C2O_O_READ | C2O_O_WRITE, &f) == 0);
    CHECK(opens == 1 && last_flags == (C2O_O_READ | C2O_O_WRITE) && fake.refs == 2);
    CHECK(vfs_open("/", S("/dev/display0"), C2O_O_READ, &g) == C2O_EBUSY);
    CHECK(fake.refs == 2 && lock_depth == 0);                   /* the refused open left nothing */
    struct file *d = vfs_dup(f);
    vfs_close(d);
    CHECK(closes == 0 && fake.refs == 2);                       /* not the last reference */
    struct iobuf io = IOBUF_KERNEL(buf);
    CHECK(vfs_devctl(f, 0x0101, &io, 40) == 7 && devctls == 1 && last_op == 0x0101 && last_len == 40);
    vfs_close(f);
    CHECK(closes == 1 && fake.refs == 1 && lock_depth == 0);
    CHECK(vfs_open("/", S("/dev/display0"), C2O_O_READ, &g) == 0 && opens == 2);
    vfs_close(g);
    CHECK(closes == 2 && fake.refs == 1);
    /* The device may refuse for its own reasons; the error comes back. */
    refuse_with = C2O_ENOMEM;
    CHECK(vfs_open("/", S("/dev/display0"), C2O_O_READ, &g) == C2O_ENOMEM && fake.refs == 1);
    refuse_with = 0;
    /* Files that aren't devices with devctl. */
    CHECK(vfs_open("/", S("/dev/input/0"), C2O_O_READ, &f) == 0);
    CHECK(vfs_devctl(f, 0x0201, &io, 0) == C2O_EINVAL);
    vfs_close(f);
    CHECK(vfs_open("/", S("/dev/console"), C2O_O_READ, &f) == 0);
    CHECK(vfs_devctl(f, 0x0101, &io, 0) == C2O_ENOSYS);   /* the terminal has its own ops (tty.c) */
    /* Whom Ctrl-C ends is up to those who can read the console. */
    CHECK(vfs_devctl(f, C2O_DEVCTL_TTY_FOREGROUND, &io, 4) == 0 && fronts == 1);
    vfs_close(f);
    CHECK(vfs_open("/", S("/dev/console"), C2O_O_READ | C2O_O_WRITE, &f) == 0);
    CHECK(vfs_devctl(f, C2O_DEVCTL_TTY_FOREGROUND, &io, 4) == 0 && fronts == 2);
    vfs_close(f);
    CHECK(vfs_open("/", S("/dev/console"), C2O_O_WRITE, &f) == 0);
    CHECK(vfs_devctl(f, C2O_DEVCTL_TTY_FOREGROUND, &io, 4) == C2O_EBADF && fronts == 2);
    CHECK(vfs_devctl(f, 0x0101, &io, 0) == C2O_ENOSYS);   /* only that one asks for it */
    vfs_close(f);
    CHECK(vfs_open("/", S("/plain"), C2O_O_WRITE | C2O_O_CREATE, &f) == 0);
    CHECK(vfs_devctl(f, 0x0101, &io, 0) == C2O_EINVAL);
    vfs_close(f);
    CHECK(in0.refs == 1 && in1.refs == 1 && lock_depth == 0);
    free(arena);
    CHECK_DONE("test_vfs_dev");
}
