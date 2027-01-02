/* win_client.h: a program's side of the connection. Our own code. */
#include "c2o.h"
#include "win_client.h"

#define PAUSE_NS 10000000ull                   /* before asking again for memory the kernel didn't have */
#define ROOM (2 * (uint64_t)WIN_PACKET_BYTES)

static uint64_t addr(const void *p) { return (uint64_t)(uintptr_t)p; }
static uint64_t now(void) { return (uint64_t)sys_clock_ns(C2O_CLOCK_MONOTONIC); }

int32_t win_env_fd(char *const *envp) {
    for (; envp && *envp; envp++) {
        const char *e = *envp, *w = WIN_ENV;
        while (*w && *e == *w) e++, w++;
        if (*w || !*e) continue;
        int32_t fd = 0;
        for (; *e >= '0' && *e <= '9' && fd < C2O_FD_MAX; e++) fd = fd * 10 + (*e - '0');
        return *e || fd >= C2O_FD_MAX ? -1 : fd;
    }
    return -1;
}

/* A message to fd: 0 or an error. Its descriptors are closed here once sent. */
static long put(int32_t fd, const void *buf, uint32_t len, const int32_t *fds, uint32_t nfds) {
    struct c2o_msg m = { addr(buf), len, addr(fds), nfds, 0, 0 };
    return sys_channel_write(fd, &m, C2O_CHAN_MOVE);
}

int win_connect(struct win_client *c, int32_t connect_fd, const char *app_id) {
    int32_t e[2];
    *c = (struct win_client){ .ch = -1 };
    long r = sys_mmap(0, ROOM, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_ANON, -1, 0);
    if (r < 0) return (int)r;
    c->room = (uint8_t *)r;
    if ((r = sys_channel_create(e))) {
        win_close(c);
        return (int)r;
    }
    c->ch = e[0];
    win_writer_init(&c->out, c->room, WIN_PACKET_BYTES, WIN_DIR_REQUEST);
    struct win_hello h = { .magic = WIN_MAGIC, .version_min = WIN_VERSION, .version_max = WIN_VERSION };
    struct win_piece id = { app_id, strlen(app_id) };
    r = win_put(&c->out, WIN_HELLO, &h, &id, 1, 0, 0) ? C2O_EINVAL : win_send(c) ? C2O_ENOMEM : 0;
    /* HELLO waits in the channel; now the server may have its end. */
    while (!r && (r = put(connect_fd, 0, 0, &e[1], 1)) == C2O_EAGAIN) {
        struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_WRITE, (uint64_t)connect_fd, 0, 0, 0 };
        r = sys_wait_many(&w, 1, ~0ull, 0);
        if (r > 0) r = 0;
    }
    if (r) {
        sys_close(e[1]);
        win_close(c);
    }
    return (int)r;
}

/* The descriptors of the packet being read that no event has handed out. */
static void drop_unread(struct win_client *c) {
    if (c->reading)
        for (uint32_t i = c->in.used; i < c->in.nfds; i++) sys_close(c->in_fds[i]);
    c->reading = 0;
}

void win_close(struct win_client *c) {
    drop_unread(c);
    for (uint32_t i = 0; i < c->out.nfds; i++) sys_close(c->out.fds[i]);
    if (c->ch >= 0) sys_close(c->ch);
    if (c->state) sys_munmap(addr(c->state), sizeof *c->state);
    if (c->room) sys_munmap(addr(c->room), ROOM);
    *c = (struct win_client){ .ch = -1 };
}

/* ---- requests ---- */
int win_send(struct win_client *c) {
    while (c->out.len || c->pong) {
        struct win_token t = { .token = c->pong };
        if (c->pong && win_put(&c->out, WIN_PONG, &t, 0, 0, 0, 0) == WIN_C_OK) c->pong = 0;     /* full: in one of its own */
        long r = put(c->ch, c->out.buf, c->out.len, c->out.fds, c->out.nfds);
        c->no_memory = r == C2O_ENOMEM;
        if (r == C2O_EAGAIN || r == C2O_ENOMEM) return 1;
        if (r) return WIN_LOST;
        win_writer_reset(&c->out);
    }
    return 0;
}

int win_add(struct win_client *c, uint16_t op, const void *fixed, const struct win_piece *pieces, unsigned npieces,
            const int32_t *fds, unsigned nfds) {
    int r = win_put(&c->out, op, fixed, pieces, npieces, fds, nfds);
    if (r != WIN_C_FULL) return r;
    int s = win_send(c);
    return s < 0 ? s : s ? WIN_C_FULL : win_put(&c->out, op, fixed, pieces, npieces, fds, nfds);
}

/* A packet with room for these records together: 0, WIN_C_FULL or WIN_LOST, as
 * win_add. So what belongs together is added whole, or not at all. (One
 * descriptor needs no look: it goes with the first record.) */
static int room_for(struct win_client *c, uint32_t bytes, uint32_t records) {
    const struct win_writer *o = &c->out;
    if (bytes <= o->cap - o->len && records <= WIN_PACKET_RECORDS - o->records) return 0;
    int s = win_send(c);
    return s > 0 ? WIN_C_FULL : s;
}

/* ---- events ---- */
/* What the library itself needs from an event. 0, or WIN_LOST. */
static int take(struct win_client *c, const struct win_record *ev) {
    if (ev->op == WIN_FATAL) c->fatal = ev->f.fatal;
    if (ev->op == WIN_PING) c->pong = ev->f.token.token;
    if (ev->op != WIN_WELCOME) return 0;
    long a = c->state ? C2O_EINVAL                 /* a second one */
                      : sys_mmap(0, sizeof *c->state, C2O_PROT_READ, C2O_MAP_SHARED, ev->fds[0], 0);
    sys_close(ev->fds[0]);
    if (a < 0) return WIN_LOST;
    c->state = (const struct win_state *)a;
    c->welcome = ev->f.welcome;
    return 0;
}

/* The next packet: 0, or an error. */
static long receive(struct win_client *c) {
    struct c2o_sender from = { 0 };
    uint8_t *buf = c->room + WIN_PACKET_BYTES;
    struct c2o_msg m = { addr(buf), WIN_PACKET_BYTES, addr(c->in_fds), WIN_PACKET_FDS, addr(&from), sizeof from };
    long r = sys_channel_read(c->ch, &m, 0);
    if (r) return r;
    c->server = from.pid;
    c->server_uid = from.uid;
    c->server_privs = from.privs;
    win_reader_init(&c->in, WIN_DIR_EVENT, buf, m.len, c->in_fds, m.nfds);
    c->reading = 1;
    return 0;
}

int win_event(struct win_client *c, struct win_record *ev, uint64_t deadline) {
    for (;;) {
        if (c->reading) {
            int r = win_next(&c->in, ev);
            if (r == WIN_C_OK) return take(c, ev) ? WIN_LOST : 1;
            drop_unread(c);
            if (r != WIN_C_END) return WIN_LOST;   /* not a server we understand */
        }
        int waiting = win_send(c);              /* if it is lost, what came before is still read */
        long r = receive(c);
        if (!r) continue;
        if (r != C2O_EAGAIN || waiting == WIN_LOST) return WIN_LOST;
        struct c2o_wait w = { C2O_WAIT_FD, C2O_WAIT_READ, (uint64_t)c->ch, 0, 0, 0 };
        uint64_t until = deadline;
        if (waiting == 1 && !c->no_memory) w.want |= C2O_WAIT_WRITE;
        if (waiting == 1 && c->no_memory && deadline && now() + PAUSE_NS < deadline) until = now() + PAUSE_NS;
        r = sys_wait_many(&w, 1, until, 0);
        if (r < 0) return r == C2O_EINTR ? C2O_EINTR : WIN_LOST;
        if (!r && until == deadline) return 0;
    }
}

/* ---- windows and pictures ---- */
uint32_t win_new_id(struct win_client *c) { return ++c->last_id; }

uint32_t win_window(struct win_client *c) {
    struct win_surface_create q = { .id = win_new_id(c), .role = WIN_ROLE_WINDOW };
    return win_add(c, WIN_SURFACE_CREATE, &q, 0, 0, 0, 0) ? 0 : q.id;
}

int win_picture_new(struct win_client *c, struct win_picture *p, uint32_t w, uint32_t h, uint32_t format) {
    *p = (struct win_picture){ .w = w, .h = h, .stride = w * 4 };
    if (w > WIN_MAX_DIM || h > WIN_MAX_DIM) return C2O_EINVAL;   /* 0 is refused below */
    if (format != WIN_XRGB8888 && format != WIN_ARGB8888) return WIN_E_FORMAT;
    /* Both or none: a pool alone would stay the server's for nothing. */
    int room = room_for(c, sizeof(struct win_pool_create) + sizeof(struct win_buffer_create), 2);
    if (room) return room;
    p->bytes = (uint64_t)p->stride * h;
    long fd = sys_shm_create(p->bytes, 0);
    if (fd < 0) return (int)fd;
    long a = sys_mmap(0, p->bytes, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_SHARED, fd, 0);
    if (a < 0) {
        sys_close(fd);
        return (int)a;
    }
    p->px = (uint32_t *)a;
    p->id = win_new_id(c);                      /* the pool's too: they are different kinds */
    struct win_pool_create pool = { .id = p->id, .bytes = p->bytes };
    struct win_buffer_create buffer = { .id = p->id, .pool = p->id, .w = w, .h_px = h, .stride = p->stride, .format = format };
    int32_t f = (int32_t)fd;
    int r = win_add(c, WIN_POOL_CREATE, &pool, 0, 0, &f, 1);
    if (r) sys_close(fd);
    else r = win_add(c, WIN_BUFFER_CREATE, &buffer, 0, 0, 0, 0);
    if (r) win_picture_free(p);
    return r;
}

void win_picture_free(struct win_picture *p) {
    if (p->px) sys_munmap(addr(p->px), p->bytes);
    *p = (struct win_picture){ 0 };
}

int win_show(struct win_client *c, uint32_t surface, const struct win_picture *p, uint32_t configure) {
    struct win_attach a = { .surface = surface, .buffer = p->id, .scale = WIN_FX };
    struct win_rects d = { .surface = surface, .all = 1 };
    struct win_commit m = { .surface = surface, .configure = configure };
    int r = room_for(c, sizeof a + sizeof d + sizeof m, 3);
    if (!r) r = win_add(c, WIN_ATTACH, &a, 0, 0, 0, 0);
    if (!r) r = win_add(c, WIN_DAMAGE, &d, 0, 0, 0, 0);
    if (!r) r = win_add(c, WIN_COMMIT, &m, 0, 0, 0, 0);
    return r;
}
