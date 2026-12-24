/* One program's events on their way out (ws.h): collected in one packet, sent
 * when the loop comes round to it. The program is never waited for. So far
 * (G9.1) one packet is all that is kept; the queue that joins moves is G9.2's.
 * Our own code. */
#include "ws.h"

void out_init(struct ws_client *c) {
    win_writer_init(&c->out.w, c->out.buf, sizeof c->out.buf, WIN_DIR_EVENT);
}

void out_drop(struct ws *w, struct ws_client *c) {
    struct win_writer *o = &c->out.w;
    for (uint32_t i = 0; i < o->nfds; i++) w->sys->close(w->sys->u, o->fds[i]);
    win_writer_reset(o);
}

void out_send(struct ws *w, struct ws_client *c) {
    struct ws_out *o = &c->out;
    if (!o->w.len || w->now < o->retry) return;
    o->retry = 0;
    switch (w->sys->send(w->sys->u, c->ch, o->w.buf, o->w.len, o->w.fds, o->w.nfds)) {
    case WS_OK: win_writer_reset(&o->w); break;
    case WS_AGAIN: break;                       /* the loop waits for room */
    case WS_NOMEM: o->retry = w->now + WS_RETRY_NS; break;
    default: c->over = 1;
    }
}

void out_put(struct ws *w, struct ws_client *c, uint16_t op, const void *fixed, const void *tail, size_t n, int32_t fd) {
    struct win_piece p = { tail, n };
    unsigned nfds = fd >= 0;
    int r = win_put(&c->out.w, op, fixed, &p, 1, &fd, nfds);
    if (r == WIN_C_FULL) {
        out_send(w, c);
        r = win_put(&c->out.w, op, fixed, &p, 1, &fd, nfds);
    }
    if (r == WIN_C_OK) return;
    /* A whole packet it hasn't made room for: it doesn't read. */
    if (fd >= 0) w->sys->close(w->sys->u, fd);
    c->over = 1;
}

/* Room is only worth waiting for when room is what is missing. */
int out_waits(const struct ws_client *c) { return c->out.w.len && !c->out.retry; }

uint64_t out_deadline(const struct ws_client *c) { return c->out.retry ? c->out.retry : WS_NEVER; }
