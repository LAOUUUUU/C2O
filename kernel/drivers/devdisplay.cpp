// /dev/display0 and /dev/input/N (G5, decision 025): the screen and the
// input devices for one program at a time. Opening one claims it (every
// other open is C2O_EBUSY until the last fd on it closes, also at exit or a
// kill); the console steps aside while the screen is owned and comes back
// after. devctl calls go through devctl_core.cpp with the kernel's
// environment below: the program's buffer is a kernel-owned shared-memory
// object (K11a) it maps, and FLUSH copies its rectangles into the frame and
// shows them. See docs/modules/devices.md. Our own code.
#include "devctl.h"
/* The vnode_ops tables below name only the calls a device has; the rest are
 * null by the language rules, as in the C file systems. clang 21 warns on
 * that in C++ (-Wmissing-designated-field-initializers, part of
 * -Wmissing-field-initializers under -Wextra); Apple clang does not. */
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#include "display.h"
#include "fdt.h"
#include "input.h"
#include "kernel.h"
#include "thread.h"
#include "timer.h"
#include "vm.h"
extern "C" {
#include "kmutex.h"
#include "process.h"
#include "shm.h"
#include "vfs.h"
}

namespace {

template <class T, class M>
T *outer(M *member, M T::*field) {
    auto off = reinterpret_cast<uintptr_t>(&(static_cast<T *>(nullptr)->*field));
    return reinterpret_cast<T *>(reinterpret_cast<uintptr_t>(member) - off);
}

// ---- /dev/display0 ----
// Lock order: dlock, then the display lock, then a process's fd table
// (MAP installs an fd). Close runs outside the VFS lock (vfs.c), so no
// path takes dlock inside an fd table or the VFS lock.
kmutex dlock = KMUTEX_INIT("devdisplay");
devdisp state;               // the owner's (under dlock)
bool busy;                   // an open file exists (under dlock)
bool test_panic_ok;          // booted with c2o.g5=panic
waitq pace_q = WAITQ_INIT;   // nobody wakes it: WAIT sleeps to a deadline

int env_mode(void *, c2o_display_info *o) {
    display_info i;
    display_lock();                          // the mode and its generation together
    int r = display_get(&i);
    uint32_t gen = display_generation();
    display_unlock();
    if (r) return -1;
    o->width = i.width;
    o->height = i.height;
    o->format = C2O_DISPLAY_XRGB8888;
    o->generation = gen;
    o->pref_width = i.pref_width;
    o->pref_height = i.pref_height;
    size_t n = strlen(i.name);
    if (n > sizeof o->name - 1) n = sizeof o->name - 1;
    memcpy(o->name, i.name, n);
    o->name[n] = 0;
    return 0;
}

void *env_buf_new(void *, uint64_t npages, int *err) {
    shm *o;
    int r = shm_create(npages * DEVCTL_PAGE, 0, &o);   // kernel-owned, zeroed
    if (r) {
        *err = r;
        return nullptr;
    }
    return o;
}

void env_buf_put(void *, void *b) { shm_put(static_cast<shm *>(b)); }

uint8_t *env_buf_page(void *, void *b, uint64_t i) {
    return reinterpret_cast<uint8_t *>(phys_to_virt(shm_page(static_cast<shm *>(b), i)));
}

int env_buf_fd(void *, void *b) {
    process *p = process_current();
    if (!p) return C2O_EINVAL;
    file *f;
    int r = shm_file(static_cast<shm *>(b), C2O_O_READ | C2O_O_WRITE, &f);
    if (r) return r;
    r = fd_install(&p->fds, f);
    if (r < 0) vfs_close(f);
    return r;
}

int env_frame_lock(void *, uint32_t gen, display_surface *s) {
    display_lock();
    if (display_generation() != gen || display_surface_get(s) != 0) {
        display_unlock();
        return C2O_ESTALE;
    }
    return 0;
}

int env_frame_unlock(void *, const display_rect *r, int n) {
    int ret = n ? display_flush_locked(r, n) : 0;
    display_unlock();
    return ret < 0 ? C2O_EAGAIN : 0;         // the device didn't take it (broken or resetting)
}

uint64_t ns_of(uint64_t c, uint64_t f) { return f ? (c / f) * 1000000000ull + (c % f) * 1000000000ull / f : 0; }

// A 60 Hz frame clock from the generic counter; the sleep ends on the
// first scheduler tick past the deadline (virtio-gpu has no vblank).
int env_wait(void *, c2o_display_wait *w) {
    uint64_t f = counter_freq(), per = f / C2O_DISPLAY_HZ;
    if (!per) return C2O_EINVAL;
    uint64_t next = (counter_now() / per + 1) * per;
    while (counter_now() < next) {
        uint32_t seq = waitq_seq(&pace_q);
        if (sched_block(&pace_q, seq, next, 1) == SCHED_INTR) return C2O_EINTR;
    }
    uint64_t now = counter_now();
    w->frame = now / per;
    w->time_ns = ns_of(now, f);
    w->generation = display_generation();
    return 0;
}

void env_test_panic(void *) { panic("deliberate panic from /dev/display0 (c2o.g5=panic)"); }

devdisp_env env = { nullptr, env_mode, env_buf_new, env_buf_put, env_buf_page, env_buf_fd,
                    env_frame_lock, env_frame_unlock, env_wait, nullptr };

// Only a read+write open claims a device: a stray read-only open (cat on
// /dev/input/0) can't take the keyboard away from the console.
constexpr unsigned CLAIM = C2O_O_READ | C2O_O_WRITE;

int disp_open(vnode *, unsigned flags) {
    if ((flags & CLAIM) != CLAIM) return C2O_EINVAL;
    kmutex_lock(&dlock);
    int r = 0;
    if (busy || display_acquire() != 0) {
        r = C2O_EBUSY;
    } else {
        busy = true;
        state = {};
    }
    kmutex_unlock(&dlock);
    return r;
}

void disp_close(vnode *) {
    kmutex_lock(&dlock);
    devdisp_close(&state, &env);             // mappings keep the buffer alive
    busy = false;
    display_release();                       // the console comes back
    kmutex_unlock(&dlock);
}

long disp_devctl(vnode *, uint32_t op, const iobuf *io, uint64_t len) {
    if (len > DEVCTL_ARG_MAX) return C2O_EINVAL;
    uint8_t arg[DEVCTL_ARG_MAX];
    // An answer must be deliverable before anything happens (a MAP's fd).
    if (devctl_op_writes(op) && len && io_check(io, len, 1)) return C2O_EFAULT;
    if (len && io_in(io, 0, arg, len)) return C2O_EFAULT;
    size_t out = 0;
    long r;
    if (op == C2O_DEVCTL_DISPLAY_WAIT) {     // sleeps; touches no owner state
        r = devdisp_call(&state, &env, op, arg, len, &out);
    } else {
        kmutex_lock(&dlock);
        r = devdisp_call(&state, &env, op, arg, len, &out);
        kmutex_unlock(&dlock);
    }
    if (out && io_out(io, 0, arg, out)) {
        // Another thread unmapped the answer after the check: don't leave
        // the caller an fd it never learned.
        if (op == C2O_DEVCTL_DISPLAY_MAP && r >= 0) {
            process *p = process_current();
            if (p) fd_close(&p->fds, r);
        }
        return C2O_EFAULT;
    }
    return r;
}

void dev_stat(vnode *v, c2o_stat *st) {
    st->type = static_cast<uint32_t>(v->type);
    st->nlink = 1;
    st->ino = devfs_ino(v);
}

const vnode_ops display_ops = {
    .flags = VOPS_UNLOCKED_IO, .stat = dev_stat, .open = disp_open, .close = disp_close, .devctl = disp_devctl,
};
vnode display_node = { &display_ops, 1, C2O_T_DEV, 0 };

// ---- /dev/input/N ----
struct InDev {
    vnode v;
    devinput st;             // under ilock
    bool busy;
};
InDev indevs[INPUT_MAX_DEVICES];
kmutex ilock = KMUTEX_INIT("devinput");
constexpr long READ_MAX = 32;            // events per read

InDev *in_of(vnode *v) { return outer(v, &InDev::v); }

int in_open(vnode *v, unsigned flags) {
    if ((flags & CLAIM) != CLAIM) return C2O_EINVAL;
    InDev *d = in_of(v);
    kmutex_lock(&ilock);
    int r = 0;
    if (d->busy) {
        r = C2O_EBUSY;
    } else {
        int a = input_acquire(d->st.device);
        if (a == 0) {
            d->busy = true;
            d->st.flags = 0;
        } else {
            r = a == -2 ? C2O_ENOMEM : C2O_EBUSY;
        }
    }
    kmutex_unlock(&ilock);
    return r;
}

void in_close(vnode *v) {
    InDev *d = in_of(v);
    kmutex_lock(&ilock);
    input_release(d->st.device);             // keys type into the console again
    d->busy = false;
    kmutex_unlock(&ilock);
}

long in_read(vnode *v, uint64_t, const iobuf *io, size_t n) {
    InDev *d = in_of(v);
    long want = devinput_read_count(n, READ_MAX);
    if (want < 0) return want;
    kmutex_lock(&ilock);
    int nonblock = (d->st.flags & C2O_INPUT_NONBLOCK) != 0;
    kmutex_unlock(&ilock);
    input_event ev[READ_MAX];
    int got = input_owner_read(d->st.device, ev, static_cast<int>(want), nonblock);
    if (got <= 0) return got;
    if (io_out(io, 0, ev, static_cast<size_t>(got) * sizeof ev[0])) return C2O_EFAULT;
    return static_cast<long>(got) * static_cast<long>(sizeof ev[0]);
}

long in_devctl(vnode *v, uint32_t op, const iobuf *io, uint64_t len) {
    InDev *d = in_of(v);
    if (len > sizeof(c2o_input_info)) return C2O_EINVAL;
    uint8_t arg[sizeof(c2o_input_info)];
    if (devctl_op_writes(op) && len && io_check(io, len, 1)) return C2O_EFAULT;
    if (len && io_in(io, 0, arg, len)) return C2O_EFAULT;
    input_device_info info;
    if (input_device_get(d->st.device, &info) != 0) return C2O_EINVAL;
    size_t out = 0;
    kmutex_lock(&ilock);
    d->st.leds = input_leds();
    long r = devinput_call(&d->st, &info, op, arg, len, &out);
    kmutex_unlock(&ilock);
    if (out && io_out(io, 0, arg, out)) return C2O_EFAULT;
    return r;
}

unsigned in_ready(vnode *v, waitq **q) { return input_owner_ready(in_of(v)->st.device, q) ? C2O_WAIT_READ : 0; }

const vnode_ops input_ops = {
    .flags = VOPS_UNLOCKED_IO, .read = in_read, .stat = dev_stat, .open = in_open, .close = in_close,
    .devctl = in_devctl, .ready = in_ready,
};

}  // namespace

extern "C" void devices_init(const struct fdt *f) {
    char t[24];
    test_panic_ok = display_bootarg(f, "c2o.g5", t, sizeof t) == 0 && !strcmp(t, "panic");
    env.test_panic = test_panic_ok ? env_test_panic : nullptr;
    display_info di;
    if (display_get(&di) == 0) {
        display_node.priv = C2O_PRIV_DEVICES;
        if (devfs_add(nullptr, "display0", &display_node) != 0) kprintf("c2o: devices: no room for display0\n");
    }
    int n = input_device_count();
    for (int i = 0; i < n; i++) {
        indevs[i].v = { &input_ops, 1, C2O_T_DEV, C2O_PRIV_DEVICES };
        indevs[i].st = { i, 0, 0 };
        char name[4] = { static_cast<char>('0' + i / 10), static_cast<char>('0' + i % 10), 0, 0 };
        if (i < 10) name[0] = static_cast<char>('0' + i), name[1] = 0;
        if (devfs_add("input", name, &indevs[i].v) != 0) kprintf("c2o: devices: no room for input/%s\n", name);
    }
    kprintf("c2o: devices: %s, %d input device%s in /dev/input%s\n",
            display_get(&di) == 0 ? "/dev/display0" : "no display", n, n == 1 ? "" : "s",
            test_panic_ok ? " (g5-panic test armed)" : "");
}
