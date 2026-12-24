/* The window server's way to the system: struct ws_sys (ws.h) over the system
 * calls. Our own code. */
#include "c2o.h"
#include "sys.h"

static uint64_t s_now(void *u) {
    (void)u;
    return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC);
}

_Static_assert(WS_WAIT_MAX == C2O_WAIT_MAX && WS_READ == C2O_WAIT_READ && WS_WRITE == C2O_WAIT_WRITE &&
               WS_HUP == C2O_WAIT_HUP, "the same bits");
static int s_wait(void *u, struct ws_wait *it, int n, uint64_t deadline) {
    (void)u;
    static struct c2o_wait w[C2O_WAIT_MAX];
    for (int i = 0; i < n; i++) w[i] = (struct c2o_wait){ C2O_WAIT_FD, it[i].want, (uint64_t)it[i].fd, 0, 0, 0 };
    long r = sys_wait_many(w, n, deadline, 0);
    if (r == C2O_ENOMEM) sys_sleep_ms(10);      /* a round without news, but not without a pause */
    else if (r < 0 && r != C2O_EINTR) return WS_BAD;
    for (int i = 0; i < n; i++) it[i].got = r > 0 ? w[i].got : 0;
    return WS_OK;
}

static void *s_pages(void *u, size_t bytes) {
    (void)u;
    long a = sys_mmap(0, bytes, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON, -1, 0);
    return a < 0 ? 0 : (void *)a;
}
static void s_pages_free(void *u, void *p, size_t bytes) {
    (void)u;
    sys_munmap((uint64_t)(uintptr_t)p, bytes);
}

/* ---- closing ----
 * A descriptor a program sent could be anything: the last one of a large file
 * on a slow disk, or a channel full of such descriptors. Closing it may take
 * long, so a second thread does that and nothing else.
 * The ring can't overflow: a descriptor is in it once at most, and leaves it
 * before its number is free again. */
#define BEHIND_MAX 64              /* from here on nothing with descriptors is read: at least 32 stay free */
static int32_t closing[C2O_FD_MAX];
static uint32_t put_in, taken;
_Static_assert(!(C2O_FD_MAX & (C2O_FD_MAX - 1)), "the counts may wrap");

static int closer(void *arg) {
    (void)arg;
    for (;;) {
        uint32_t n = __atomic_load_n(&put_in, __ATOMIC_ACQUIRE), i = taken;
        if (i == n) {
            sys_futex_wait(&put_in, n, 4, C2O_FUTEX_FOREVER);
            continue;
        }
        int32_t fd = closing[i % C2O_FD_MAX];
        __atomic_store_n(&taken, i + 1, __ATOMIC_RELEASE);
        sys_close(fd);
    }
    return 0;
}

static void s_close(void *u, int32_t fd) {
    static uint8_t stack[4096] __attribute__((aligned(16)));
    static int runs;
    (void)u;
    if (!runs) runs = thread_start(closer, 0, stack, sizeof stack, 0, 0, C2O_THREAD_DETACHED) > 0;
    if (!runs) {                                /* no memory for it: the next one tries again */
        sys_close(fd);
        return;
    }
    closing[put_in % C2O_FD_MAX] = fd;
    __atomic_store_n(&put_in, put_in + 1, __ATOMIC_RELEASE);
    sys_futex_wake(&put_in, 1);
}

static int s_recv(void *u, int32_t ch, struct ws_msg *m) {
    (void)u;
    struct c2o_sender from = { 0 };
    int behind = put_in - __atomic_load_n(&taken, __ATOMIC_ACQUIRE) > BEHIND_MAX;
    struct c2o_msg q = { (uint64_t)(uintptr_t)m->buf, WIN_PACKET_BYTES, (uint64_t)(uintptr_t)m->fds, behind ? 0 : WIN_PACKET_FDS,
                         (uint64_t)(uintptr_t)&from, sizeof from };
    long r = sys_channel_read(ch, &q, 0);
    if (r == C2O_EAGAIN) return WS_AGAIN;
    if (r == C2O_ENOMEM || r == C2O_EMFILE || (r == C2O_EMSGSIZE && behind)) return WS_NOMEM;   /* it stays in the channel */
    if (r) return WS_GONE;
    m->len = (uint32_t)q.len;
    m->nfds = (uint32_t)q.nfds;
    m->pid = from.pid;
    return WS_OK;
}
static int s_send(void *u, int32_t ch, const void *buf, uint32_t len, const int32_t *fds, uint32_t nfds) {
    (void)u;
    struct c2o_msg q = { (uint64_t)(uintptr_t)buf, len, (uint64_t)(uintptr_t)fds, nfds, 0, 0 };
    switch (sys_channel_write(ch, &q, C2O_CHAN_MOVE)) {
    case 0: return WS_OK;
    case C2O_EAGAIN: return WS_AGAIN;
    case C2O_ENOMEM: return WS_NOMEM;
    default: return WS_GONE;
    }
}
static int no_room(long r) { return r == C2O_ENOMEM || r == C2O_EAGAIN || r == C2O_EMFILE; }

static int s_pool_map(void *u, int32_t fd, uint64_t bytes, const uint8_t **at) {
    (void)u;
    long a = sys_mmap(0, bytes, C2O_PROT_READ, C2O_MAP_SHARED, fd, 0);
    if (a < 0) return no_room(a) ? WS_NOMEM : WS_BAD;
    *at = (const uint8_t *)a;
    return WS_OK;
}
static void s_pool_unmap(void *u, const uint8_t *at, uint64_t bytes) {
    (void)u;
    sys_munmap((uint64_t)(uintptr_t)at, bytes);
}

static int s_state_new(void *u, struct win_state **page, int32_t *fd) {
    (void)u;
    long o = sys_shm_create(sizeof(struct win_state), 0);
    if (o < 0) return WS_NOMEM;
    long a = sys_mmap(0, sizeof(struct win_state), C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_SHARED, o, 0);
    long ro = a < 0 ? a : sys_shm_restrict(o);
    sys_close(o);
    if (ro < 0) {
        if (a >= 0) sys_munmap((uint64_t)a, sizeof(struct win_state));
        return WS_NOMEM;
    }
    *page = (struct win_state *)a;
    *fd = (int32_t)ro;
    return WS_OK;
}
static void s_state_free(void *u, struct win_state *page) {
    (void)u;
    sys_munmap((uint64_t)(uintptr_t)page, sizeof *page);
}

static int s_screen(void *u, struct ws_screen *s) {
    (void)u;
    struct c2o_display_info info;
    struct c2o_display_map map;
    if (s->px) sys_munmap((uint64_t)(uintptr_t)s->px, (uint64_t)s->stride * 4 * (uint32_t)s->h);
    s->px = 0;
    if (sys_devctl(SCREEN_FD, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info) < 0 ||
        sys_devctl(SCREEN_FD, C2O_DEVCTL_DISPLAY_MAP, &map, sizeof map) < 0)
        return WS_BAD;
    *s = (struct ws_screen){ .w = (int32_t)map.width, .h = (int32_t)map.height, .stride = (int32_t)(map.stride / 4),
                             .generation = map.generation };
    long a = sys_mmap(0, (uint64_t)map.stride * map.height, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_SHARED, map.fd, 0);
    sys_close(map.fd);                          /* the mapping keeps the buffer */
    if (a < 0) return WS_BAD;
    s->px = (uint32_t *)a;
    for (size_t i = 0; i < sizeof s->name - 1 && i < sizeof info.name && info.name[i]; i++) s->name[i] = info.name[i];
    return WS_OK;
}

_Static_assert(WS_DAMAGE_MAX <= C2O_DISPLAY_FLUSH_MAX, "one FLUSH takes all the damage");
static int s_flush(void *u, const struct ws_screen *s, const struct ws_box *b, int n) {
    (void)u;
    struct { struct c2o_display_flush h; struct c2o_rect r[WS_DAMAGE_MAX]; } f = { .h = { s->generation, (uint32_t)n } };
    for (int i = 0; i < n; i++)
        f.r[i] = (struct c2o_rect){ (uint32_t)b[i].x0, (uint32_t)b[i].y0, (uint32_t)(b[i].x1 - b[i].x0),
                                    (uint32_t)(b[i].y1 - b[i].y0) };
    switch (sys_devctl(SCREEN_FD, C2O_DEVCTL_DISPLAY_FLUSH, &f, sizeof f.h + (size_t)n * sizeof f.r[0])) {
    case 0: return WS_OK;
    case C2O_EAGAIN: return WS_AGAIN;
    case C2O_ESTALE: return WS_STALE;
    default: return WS_BAD;
    }
}

static int s_alive(void *u, int32_t pid) {
    (void)u;
    return sys_kill(pid, 0) != C2O_ESRCH;       /* not allowed to: it is there */
}

const struct ws_sys ws_system = {
    .now = s_now, .wait = s_wait, .pages = s_pages, .pages_free = s_pages_free, .recv = s_recv, .send = s_send,
    .close = s_close, .pool_map = s_pool_map, .pool_unmap = s_pool_unmap, .state_new = s_state_new,
    .state_free = s_state_free, .screen = s_screen, .flush = s_flush,
    .alive = s_alive,
};
