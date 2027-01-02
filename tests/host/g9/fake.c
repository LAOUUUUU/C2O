/* fake.h: the machine behind the window server's host tests. Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include "fake.h"

struct fake fake;

enum kind { CHANNEL = 1, SHM, PIPE };
struct object {
    enum kind kind;
    int refs;
    struct object *peer;               /* CHANNEL: the other end, NULL once it is closed */
    struct message *head, *tail;       /* CHANNEL: waiting here */
    int queued;
    size_t queued_bytes;
    uint8_t *mem;                      /* SHM */
    uint64_t bytes;
    int ready;                         /* PIPE */
};
struct handle { struct object *o; int read_only; };
#define SERVER_PID 7
struct message {
    struct message *next;
    int32_t pid;
    uint64_t at;                       /* when it was written */
    uint32_t len, nfds;
    struct handle h[C2O_CHAN_FDS];
    uint8_t data[];
};
struct mapping { void *at; uint64_t len; struct object *o; };

#define FDS 4096
#define MAPS 8192
static struct handle table[FDS];
static struct mapping map[MAPS];

static _Noreturn void broken(const char *what) {
    fprintf(stderr, "fake: %s\n", what);
    abort();
}

/* ---- objects ---- */
static void put(struct object *o) {
    if (--o->refs) return;
    if (o->peer) o->peer->peer = NULL;
    struct message *m = o->head;
    while (m) {
        struct message *n = m->next;
        for (uint32_t i = 0; i < m->nfds; i++) put(m->h[i].o);
        free(m);
        m = n;
    }
    free(o->mem);
    free(o);
}
static struct object *object(enum kind k) {
    struct object *o = calloc(1, sizeof *o);
    o->kind = k;
    return o;
}
static int32_t give(struct object *o, int read_only) {
    for (int32_t i = 3; i < FDS; i++)
        if (!table[i].o) {
            o->refs++;
            table[i] = (struct handle){ o, read_only };
            return i;
        }
    broken("no descriptor left");
}
static struct object *of(long fd) { return fd >= 0 && fd < FDS ? table[fd].o : NULL; }

long sys_close(long fd) {
    struct object *o = of(fd);
    if (!o) broken("close of a descriptor that isn't open");
    table[fd].o = NULL;
    put(o);
    return 0;
}

int32_t fake_pipe(void) { return give(object(PIPE), 0); }
void fake_ready(int32_t p) { of(p)->ready = 1; }
int32_t fake_dup(int32_t fd) { return give(of(fd), table[fd].read_only); }
int fake_queued(int32_t ch) { return of(ch)->queued; }
int32_t fake_shm(uint64_t claimed) {
    struct object *o = object(SHM);
    o->bytes = claimed;
    return give(o, 0);
}

/* ---- memory ---- */
static void *keep(void *at, uint64_t len, struct object *o) {
    for (int i = 0; i < MAPS; i++)
        if (!map[i].at) {
            map[i] = (struct mapping){ at, len, o };
            if (o) o->refs++;
            return at;
        }
    broken("no mapping left");
}
static void unmap(const void *at, uint64_t len) {
    for (int i = 0; i < MAPS; i++)
        if (map[i].at == at && map[i].len == len) {
            struct object *o = map[i].o;
            map[i].at = NULL;
            if (!o) free((void *)(uintptr_t)at);
            else {
                if (!o->mem) free((void *)(uintptr_t)at);
                put(o);
            }
            return;
        }
    broken("unmap of something that isn't mapped so");
}

static int less(int *n) {              /* whether this call is one that fails */
    if (!*n) return 0;
    --*n;
    return 1;
}

static uint64_t whole_pages(uint64_t n) { return (n + 4095) & ~4095ull; }

long sys_shm_create(uint64_t size, long flags) {
    if (flags || !size || size > C2O_SHM_SIZE_MAX) return C2O_EINVAL;
    if (less(&fake.no_shm)) return C2O_ENOMEM;
    struct object *o = object(SHM);
    o->bytes = whole_pages(size);
    o->mem = calloc(1, o->bytes);
    return give(o, 0);
}

static long map_object(long fd, uint64_t len, int write, void **at) {
    struct object *o = of(fd);
    if (!o) return C2O_EBADF;
    if (o->kind != SHM || !len || whole_pages(len) > o->bytes) return C2O_EINVAL;
    if (write && table[fd].read_only) return C2O_EBADF;
    /* Without memory: an address of its own, for unmap. */
    *at = keep(o->mem ? o->mem : malloc(1), len, o);
    return 0;
}

long sys_mmap(uint64_t addr, uint64_t len, long prot, long flags, long fd, uint64_t off) {
    void *at = NULL;
    if (addr || off || !len) return C2O_EINVAL;
    if (less(&fake.no_mmap)) return C2O_ENOMEM;
    if (flags == C2O_MAP_ANON) return (long)keep(calloc(1, len), len, NULL);
    if (flags != C2O_MAP_SHARED) return C2O_EINVAL;
    long r = map_object(fd, len, (prot & C2O_PROT_WRITE) != 0, &at);
    return r ? r : (long)at;
}
long sys_munmap(uint64_t addr, uint64_t len) {
    unmap((void *)(uintptr_t)addr, len);
    return 0;
}

/* ---- channels, as kernel/core/chan.c has them ---- */
long sys_channel_create(int32_t fds[2]) {
    if (less(&fake.no_channel)) return C2O_EAGAIN;
    struct object *a = object(CHANNEL), *b = object(CHANNEL);
    a->peer = b;
    b->peer = a;
    fds[0] = give(a, 0);
    fds[1] = give(b, 0);
    return 0;
}

static int has_room(const struct object *to) {
    int most = fake.queue ? fake.queue : C2O_CHAN_QUEUE_MSGS;
    return to->queued < most && to->queued_bytes + C2O_CHAN_BYTES <= C2O_CHAN_QUEUE_BYTES;   /* chanq_room */
}

static long channel_write(long fd, const void *buf, uint64_t len, const int32_t *fds, uint64_t nfds, int32_t pid) {
    struct object *o = of(fd);
    if (!o) return C2O_EBADF;
    if (o->kind != CHANNEL) return C2O_EINVAL;
    if (len > C2O_CHAN_BYTES || nfds > C2O_CHAN_FDS) return C2O_EMSGSIZE;
    for (uint64_t i = 0; i < nfds; i++) {
        if (!of(fds[i])) return C2O_EBADF;
        if (of(fds[i]) == o || of(fds[i]) == o->peer) return C2O_EINVAL;
    }
    struct object *to = o->peer;
    if (!to) return C2O_EPIPE;
    if (to->queued >= (fake.queue && pid == SERVER_PID ? fake.queue : C2O_CHAN_QUEUE_MSGS) || to->queued_bytes + len > C2O_CHAN_QUEUE_BYTES) return C2O_EAGAIN;
    struct message *m = calloc(1, sizeof *m + len);
    m->pid = pid;
    m->at = fake.now;
    m->len = (uint32_t)len;
    m->nfds = (uint32_t)nfds;
    if (len) memcpy(m->data, buf, len);
    for (uint64_t i = 0; i < nfds; i++) {      /* C2O_CHAN_MOVE */
        m->h[i] = table[fds[i]];
        table[fds[i]].o = NULL;
    }
    if (to->tail) to->tail->next = m;
    else to->head = m;
    to->tail = m;
    to->queued++;
    to->queued_bytes += len;
    return 0;
}

static long channel_read(long fd, void *buf, uint64_t cap, int32_t *fds, uint64_t maxfds, struct message *info) {
    struct object *o = of(fd);
    if (!o) return C2O_EBADF;
    if (o->kind != CHANNEL) return C2O_EINVAL;
    struct message *m = o->head;
    if (!m) return o->peer ? C2O_EAGAIN : C2O_EPIPE;
    if (m->len > cap || m->nfds > maxfds) return C2O_EMSGSIZE;
    o->head = m->next;
    if (!o->head) o->tail = NULL;
    o->queued--;
    o->queued_bytes -= m->len;
    memcpy(info, m, sizeof *m);
    if (m->len) memcpy(buf, m->data, m->len);
    for (uint32_t i = 0; i < m->nfds; i++) {
        fds[i] = give(m->h[i].o, m->h[i].read_only);
        m->h[i].o->refs--;                     /* the message's own */
    }
    free(m);
    return 0;
}

long sys_channel_write(long fd, const struct c2o_msg *m, long flags) {
    if (flags != C2O_CHAN_MOVE) broken("the library moves its descriptors");
    if (less(&fake.no_write)) return C2O_ENOMEM;
    if (less(&fake.write_lost)) return C2O_EPIPE;
    return channel_write(fd, (const void *)(uintptr_t)m->buf, m->len, (const int32_t *)(uintptr_t)m->fds, m->nfds, fake.pid);
}
long sys_channel_read(long fd, struct c2o_msg *m, long flags) {
    struct message info;
    if (flags) return C2O_EINVAL;
    long r = channel_read(fd, (void *)(uintptr_t)m->buf, m->len, (int32_t *)(uintptr_t)m->fds, m->nfds, &info);
    if (r) return r;
    fake.read_at = info.at;
    m->len = info.len;
    m->nfds = info.nfds;
    if (m->sender) {
        struct c2o_sender s = { .pid = info.pid, .uid = 20, .privs = C2O_PRIV_URGENT };
        memcpy((void *)(uintptr_t)m->sender, &s, m->sender_len < sizeof s ? m->sender_len : sizeof s);
    }
    return 0;
}

/* What holds for a descriptor, or -1 if it can't be waited on. */
static int state_of(int32_t fd) {
    struct object *o = of(fd);
    if (!o) return -1;
    if (o->kind == PIPE) return o->ready ? (int)C2O_WAIT_READ : 0;
    if (o->kind != CHANNEL) return -1;
    unsigned r = o->head ? C2O_WAIT_READ : 0;
    if (!o->peer) r |= C2O_WAIT_HUP;
    else if (has_room(o->peer)) r |= C2O_WAIT_WRITE;
    return (int)r;
}

long sys_clock_ns(long clock) {
    (void)clock;
    fake.now += (uint64_t)fake.clock_step;
    return (long)fake.now;
}

/* A program waits: the server gets its turns meanwhile. When that changes
 * nothing, time passes until the deadline. */
long sys_wait_many(const struct c2o_wait *w, long n, uint64_t deadline, long flags) {
    if (n != 1 || flags || w->kind != C2O_WAIT_FD) return C2O_EINVAL;
    for (int i = 0; i < 100; i++) {
        int got = state_of((int32_t)w->id);
        if (got < 0) return C2O_EINVAL;
        if (got & (int)(w->want | C2O_WAIT_HUP)) return 1;
        if (!deadline || !fake.turn) break;
        int32_t me = fake.pid;
        fake.turn();
        fake.pid = me;
    }
    if (deadline == ~0ull) broken("a program waits for ever");
    if (fake.now < deadline) fake.now = deadline;
    return 0;
}

/* ---- the server's side ---- */
static uint64_t f_now(void *u) { (void)u; return (uint64_t)sys_clock_ns(0); }
static int f_wait(void *u, struct ws_wait *it, int n, uint64_t deadline) {
    (void)u;
    fake.waits++;
    fake.deadline = deadline;
    fake.waited = n;
    fake.waited_write = 0;
    int any = 0;
    if (n > WS_WAIT_MAX) broken("too many things to wait for");
again:
    for (int i = 0; i < n; i++) {
        int got = state_of(it[i].fd);
        if (got < 0) return WS_BAD;            /* one bad item fails the whole wait */
        it[i].got = (uint32_t)got & (it[i].want | WS_HUP);
        fake.waited_write += (it[i].want & WS_WRITE) != 0;
        any |= it[i].got != 0;
    }
    if (fake.next && !any && deadline > fake.now) {
        uint64_t t = fake.next();
        if (t < deadline) {
            if (t > fake.now) fake.now = t;
            fake.happen();
            fake.waited_write = 0;
            goto again;
        }
        if (deadline != WS_NEVER) fake.now = deadline;
    }
    if (fake.sleeps && !any && deadline != WS_NEVER && deadline > fake.now) fake.now = deadline;
    return WS_OK;
}
static void *f_pages(void *u, size_t n) {
    (void)u;
    return less(&fake.no_pages) ? NULL : keep(calloc(1, n), n, NULL);
}
static void f_pages_free(void *u, void *p, size_t n) { (void)u; unmap(p, n); }
static int is_poor(int32_t ch) { return !fake.poor || (of(ch) && of(ch)->peer && of(ch)->peer == of(fake.poor)); }
static int f_recv(void *u, int32_t ch, struct ws_msg *m) {
    (void)u;
    struct message info;
    if (of(ch) && of(ch)->head && is_poor(ch) && !less(&fake.skip_recv) && less(&fake.no_recv)) return WS_NOMEM;
    long r = channel_read(ch, m->buf, WIN_PACKET_BYTES, m->fds, WIN_PACKET_FDS, &info);
    if (r) return r == C2O_EAGAIN ? WS_AGAIN : WS_GONE;
    m->len = info.len;
    m->nfds = info.nfds;
    m->pid = info.pid;
    return WS_OK;
}
static int f_send(void *u, int32_t ch, const void *buf, uint32_t len, const int32_t *fds, uint32_t nfds) {
    (void)u;
    if (is_poor(ch) && !less(&fake.skip_send) && less(&fake.no_send)) return WS_NOMEM;
    if (less(&fake.send_gone)) return WS_GONE;
    long r = channel_write(ch, buf, len, fds, nfds, SERVER_PID);
    return !r ? WS_OK : r == C2O_EAGAIN ? WS_AGAIN : WS_GONE;
}
static void f_close(void *u, int32_t fd) { (void)u; sys_close(fd); }
static int f_pool_map(void *u, int32_t fd, uint64_t bytes, const uint8_t **at) {
    (void)u;
    void *p;
    if (less(&fake.no_map)) return WS_NOMEM;
    if (map_object(fd, bytes, 0, &p)) return WS_BAD;
    *at = p;
    return WS_OK;
}
static void f_pool_unmap(void *u, const uint8_t *at, uint64_t bytes) { (void)u; unmap(at, bytes); }
static int f_state_new(void *u, struct win_state **page, int32_t *fd) {
    (void)u;
    void *p;
    if (less(&fake.no_state)) return WS_NOMEM;
    long o = sys_shm_create(sizeof **page, 0);
    if (o < 0) return WS_NOMEM;
    map_object(o, sizeof **page, 1, &p);
    *page = p;
    table[o].read_only = 1;
    *fd = (int32_t)o;
    return WS_OK;
}
static void f_state_free(void *u, struct win_state *p) { (void)u; unmap(p, sizeof *p); }

static int f_alive(void *u, int32_t pid) {
    (void)u;
    fake.alives++;
    return pid != fake.dead;
}

/* ---- keyboards and pointers ----
 * Each is a pipe that is ready while it has events. */
#define EVENTS 4096
static struct { int32_t fd; uint32_t from, n; int gone; struct ws_input ev[EVENTS]; } device[WS_MAX_INPUTS];
static uint32_t kind_of(int i) { return !fake.no_keyboard && (fake.no_pointer || i == 0 || i > 2) ? WS_DEV_KEYS : WS_DEV_POINTER; }
static int f_inputs(void *u, int32_t *fds, int max) {
    (void)u;
    if (fake.ninputs > max) broken("more devices than there is room for");
    if (fake.no_watch) return WS_BAD;
    for (int i = 0; i < fake.ninputs; i++) {
        device[i].from = device[i].n = 0;
        device[i].gone = 0;
        fds[i] = device[i].fd = fake_pipe();
    }
    return fake.ninputs;
}
void fake_event(int n, struct ws_input e) {
    if (device[n].n - device[n].from == EVENTS) broken("too many events");
    /* As the kernel: each press of a lock key on a keyboard changes its light, at once. */
    if (e.type == 1 && e.value == 1 && (kind_of(n) & WS_DEV_KEYS))
        fake.locks ^= e.code == 58 ? WIN_MOD_CAPS : e.code == 69 ? WIN_MOD_NUM : 0;
    device[n].ev[device[n].n++ % EVENTS] = e;
    of(device[n].fd)->ready = 1;
}
void fake_unplug(int n) {
    device[n].gone = 1;
    of(device[n].fd)->ready = 1;
}
static int f_input(void *u, int32_t fd, struct ws_input *ev, int max) {
    int i = 0, n = 0;
    (void)u;
    while (i < fake.ninputs && device[i].fd != fd) i++;
    if (i == fake.ninputs) broken("no such input device");
    if (max > FAKE_INPUT_READ) max = FAKE_INPUT_READ;
    for (; n < max && device[i].from != device[i].n; device[i].from++) ev[n++] = device[i].ev[device[i].from % EVENTS];
    of(fd)->ready = device[i].gone || device[i].from != device[i].n;
    if (device[i].gone > 1) broken("read of a device that is gone");
    if (device[i].gone && !n) device[i].gone = 2;
    return device[i].gone > 1 ? WS_GONE : n;
}
static uint32_t f_device(void *u, int32_t fd) {
    int i = 0;
    void (*asked)(void) = fake.asked;
    (void)u;
    fake.asked = NULL;
    if (asked) asked();
    while (i < fake.ninputs && device[i].fd != fd) i++;
    if (i == fake.ninputs) broken("no such input device");
    return kind_of(i) | (fake.locks & WIN_MOD_CAPS ? WS_DEV_CAPS : 0) | (fake.locks & WIN_MOD_NUM ? WS_DEV_NUM : 0);
}
static void inputs_close(void) {
    for (int i = 0; i < fake.ninputs; i++) sys_close(device[i].fd);
    fake.ninputs = 0;
}

static uint32_t *buffer;
static int f_screen(void *u, struct ws_screen *s) {
    (void)u;
    if (fake.screen_result) return fake.screen_result;
    if (s->px != buffer) broken("a screen buffer that isn't ours");
    free(buffer);
    free(fake.shown);
    size_t n = (size_t)(fake.w + FAKE_PAD) * (size_t)fake.h;
    buffer = malloc(n * 4);
    fake.shown = calloc((size_t)fake.w * (size_t)fake.h, 4);
    for (size_t i = 0; i < n; i++) buffer[i] = FAKE_POISON;
    *s = (struct ws_screen){ buffer, fake.w, fake.h, fake.w + FAKE_PAD, fake.generation, "fake" };
    return WS_OK;
}
static int f_flush(void *u, const struct ws_screen *s, const struct ws_box *b, int n) {
    (void)u;
    if (fake.flush_result) {
        int r = fake.flush_result;
        fake.flush_result = 0;
        return r;
    }
    if (n < 1 || n > WS_DAMAGE_MAX) broken("a flush of nothing, or of too much");
    if (s->generation != fake.generation) return WS_STALE;
    fake.flushes++;
    for (int i = 0; i < n; i++) {
        if (b[i].x0 < 0 || b[i].y0 < 0 || b[i].x1 > s->w || b[i].y1 > s->h || box_empty(b[i]))
            broken("a flush outside the screen");
        fake.last_box = b[i];
        fake.flushed_boxes++;
        for (int32_t y = b[i].y0; y < b[i].y1; y++)
            memcpy(fake.shown + (size_t)y * (size_t)s->w + b[i].x0, s->px + (size_t)y * (size_t)s->stride + b[i].x0,
                   (size_t)(b[i].x1 - b[i].x0) * 4);
    }
    fake.now += fake.flush_ns;
    return WS_OK;
}

const struct ws_sys fake_sys = {
    .now = f_now, .wait = f_wait, .pages = f_pages, .pages_free = f_pages_free, .recv = f_recv, .send = f_send,
    .close = f_close, .pool_map = f_pool_map, .pool_unmap = f_pool_unmap, .state_new = f_state_new,
    .state_free = f_state_free, .screen = f_screen, .flush = f_flush,
    .alive = f_alive, .inputs = f_inputs, .input = f_input, .device = f_device,
};

int fake_padding_ok(const struct ws_screen *s) {
    for (int32_t y = 0; y < s->h; y++)
        for (int32_t x = s->w; x < s->stride; x++)
            if (s->px[(size_t)y * (size_t)s->stride + (size_t)x] != FAKE_POISON) return 0;
    return 1;
}

void fake_reset(int32_t w, int32_t h) {
    free(buffer);
    free(fake.shown);
    buffer = NULL;
    fake = (struct fake){ .now = 1000000, .pid = 100, .w = w, .h = h, .generation = 1 };
}
int fake_left(void) {
    int n = 0;
    inputs_close();                    /* they stay open to the server's end */
    for (int i = 0; i < FDS; i++) n += table[i].o != NULL;
    for (int i = 0; i < MAPS; i++) n += map[i].at != NULL;
    return n;
}
