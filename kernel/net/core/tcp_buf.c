/* TCP's memory (N2a, decision 036): what a connection may take, and the
 * chunked buffers. Every byte counts against the pool and against TCP's part
 * of it. In that part each full block has one chunk per direction set aside,
 * so that a connection can always go on; the rest is shared, and a buffer may
 * take as much of it as is still free, as with the queues of UDP, within what
 * its owner may have. Our own code. */
#include "tcp_int.h"

size_t tcp_min(const struct net_stack *s, int dir)
{
    size_t n = pb_raw_cost(&s->pool, TCP_CHUNK);
    return dir == TX ? n + pb_raw_cost(&s->pool, TCP_SEG0 * sizeof(struct tseg)) : n;
}

size_t tcp_beyond(const struct net_stack *s, int dir, size_t used)
{
    size_t min = tcp_min(s, dir);
    return used > min ? used - min : 0;
}

void *tcp_take(struct net_stack *s, struct net_tcp *c, int dir, size_t n)
{
    struct tcp_stack *t = &s->tcp;
    size_t cost = pb_raw_cost(&s->pool, n);
    size_t was = tcp_beyond(s, dir, c->used[dir]), then = tcp_beyond(s, dir, c->used[dir] + cost);
    if (then > was && (then > t->shared_max - t->shared || then - was > tcp_own_left(s, c->ep.owner)))
        return NULL;
    void *m = pb_raw_take(&s->pool, n, 0);
    if (!m)
        return NULL;
    memset(m, 0, n);
    c->used[dir] += (uint32_t)cost;
    tcp_charge(s, c->ep.owner, cost);
    t->shared += then - was;
    t->owner[c->ep.owner].shared += then - was;
    return m;
}

void tcp_give(struct net_stack *s, struct net_tcp *c, int dir, void *m, size_t n)
{
    size_t cost = pb_raw_cost(&s->pool, n);
    size_t was = tcp_beyond(s, dir, c->used[dir]);
    c->used[dir] -= (uint32_t)cost;
    size_t less = was - tcp_beyond(s, dir, c->used[dir]);
    tcp_credit(s, c->ep.owner, cost);
    s->tcp.shared -= less;
    s->tcp.owner[c->ep.owner].shared -= less;
    pb_raw_give(&s->pool, m, n);
}

/* ---- chunks ---- */

static struct tbuf *buf(struct net_tcp *c, int dir) { return dir == TX ? &c->tx : &c->rx; }

static uint8_t **slot(const struct tbuf *b, uint32_t i)
{
    if (!b->cap)
        return i ? NULL : (uint8_t **)&b->u.one;
    return i < b->cap ? &b->u.dir[(b->head + i) & (b->cap - 1u)] : NULL;
}

static int grow(struct net_stack *s, struct net_tcp *c, int dir, uint32_t i)
{
    struct tbuf *b = buf(c, dir);
    uint32_t cap = b->cap ? b->cap : 2;
    while (cap <= i)
        cap *= 2;
    if (cap > 256)
        return 0;               /* no buffer is that long */
    uint8_t **d = tcp_take(s, c, dir, cap * sizeof(*d));
    if (!d)
        return 0;
    if (!b->cap) {
        d[0] = b->u.one;
    } else {
        for (uint32_t k = 0; k < b->cap; k++)
            d[k] = b->u.dir[(b->head + k) & (b->cap - 1u)];
        tcp_give(s, c, dir, b->u.dir, b->cap * sizeof(*d));
    }
    b->u.dir = d;
    b->cap = (uint16_t)cap;
    b->head = 0;
    return 1;
}

/* Nothing left: no directory either, an idle connection keeps no buffers. */
static void tidy(struct net_stack *s, struct net_tcp *c, int dir)
{
    struct tbuf *b = buf(c, dir);
    if (b->chunks)
        return;
    if (b->cap)
        tcp_give(s, c, dir, b->u.dir, b->cap * sizeof(*b->u.dir));
    b->u.one = NULL;
    b->cap = b->head = b->off = 0;
}

int tb_need(struct net_stack *s, struct net_tcp *c, int dir, uint32_t at)
{
    struct tbuf *b = buf(c, dir);
    uint32_t i = (b->off + at) / TCP_CHUNK;
    uint8_t **p = slot(b, i);
    if (!p) {
        if (!grow(s, c, dir, i))
            return 0;
        p = slot(b, i);
    }
    if (!*p) {
        *p = tcp_take(s, c, dir, TCP_CHUNK);
        if (!*p) {
            tidy(s, c, dir);    /* an empty directory must not eat into the minimum */
            return 0;
        }
        b->chunks++;
    }
    return 1;
}

uint32_t tb_span(const struct tbuf *b, uint32_t at, uint8_t **p)
{
    uint32_t pos = b->off + at;
    uint8_t **q = slot(b, pos / TCP_CHUNK);
    if (!q || !*q)
        return 0;
    *p = *q + pos % TCP_CHUNK;
    return TCP_CHUNK - pos % TCP_CHUNK;
}

uint32_t tb_write(struct net_stack *s, struct net_tcp *c, int dir, uint32_t at, const uint8_t *p, uint32_t n)
{
    uint32_t done = 0;
    while (done < n) {
        uint8_t *to;
        if (!tb_need(s, c, dir, at + done))
            break;
        uint32_t k = min32(tb_span(buf(c, dir), at + done, &to), n - done);
        memcpy(to, p + done, k);
        done += k;
    }
    return done;
}

void tb_copy(const struct tbuf *b, uint32_t at, uint8_t *to, uint32_t n)
{
    for (uint32_t done = 0; done < n; ) {
        uint8_t *from;
        uint32_t k = min32(tb_span(b, at + done, &from), n - done);
        if (!k)
            return;             /* cannot be: the caller knows what is there */
        memcpy(to + done, from, k);
        done += k;
    }
}

static void free_chunk(struct net_stack *s, struct net_tcp *c, int dir, uint8_t **p)
{
    if (!*p)
        return;
    tcp_give(s, c, dir, *p, TCP_CHUNK);
    *p = NULL;
    buf(c, dir)->chunks--;
}

void tb_cut(struct net_stack *s, struct net_tcp *c, int dir, uint32_t len)
{
    struct tbuf *b = buf(c, dir);
    uint32_t n = b->cap ? b->cap : 1;
    for (uint32_t i = len ? (b->off + len - 1) / TCP_CHUNK + 1 : 0; i < n; i++)
        free_chunk(s, c, dir, slot(b, i));
    tidy(s, c, dir);
}

void tb_drop(struct net_stack *s, struct net_tcp *c, int dir, uint32_t n)
{
    struct tbuf *b = buf(c, dir);
    uint32_t pos = b->off + n;
    for (; pos >= TCP_CHUNK; pos -= TCP_CHUNK) {
        uint8_t **p = slot(b, 0);
        free_chunk(s, c, dir, p);
        if (b->cap)
            b->head = (uint16_t)((b->head + 1u) & (b->cap - 1u));
    }
    b->off = (uint16_t)pos;
}

/* Bytes that could still go into a buffer that holds len and may hold most. */
static uint32_t space(const struct net_stack *s, const struct net_tcp *c, int dir, uint32_t len, uint32_t most)
{
    const struct tbuf *b = dir == TX ? &c->tx : &c->rx;
    size_t one = pb_raw_cost(&s->pool, TCP_CHUNK), min = tcp_min(s, dir), used = c->used[dir];
    size_t was = tcp_beyond(s, dir, used), left = s->tcp.shared_max - s->tcp.shared;
    /* Half of the difference: what it takes also leaves less free. */
    size_t free = left > was ? (left - was) / 2 : 0, own = tcp_own_left(s, c->ep.owner);
    size_t more = (used < min ? min - used : 0) + (free < own ? free : own);
    size_t bytes = (b->chunks + more / one) * TCP_CHUNK, taken = (size_t)b->off + len;
    bytes = bytes > taken ? bytes - taken : 0;
    uint32_t room = most > len ? most - len : 0;
    return bytes < room ? (uint32_t)bytes : room;
}

uint32_t tcp_rx_space(const struct net_stack *s, const struct net_tcp *c)
{
    /* Without a reader it is thrown away on arrival, and needs none. */
    return c->flags & F_RD_SHUT ? c->rcvbuf : space(s, c, RX, c->rx_len, c->rcvbuf);
}

uint32_t tcp_tx_space(const struct net_stack *s, const struct net_tcp *c)
{
    return space(s, c, TX, c->tx_len, c->sndbuf);
}
