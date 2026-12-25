/* TCP: connections and listeners as programs see them, the table of
 * endpoints, ports, clocks and the end of things (N2a, decision 036). The
 * interface is net_tcp.h. Our own code. */
#include "tcp_int.h"

_Static_assert(NET_TCP_FIN2_MS == 2 * NET_TCP_MSL_MS, "both wait in one list, in order of their ends");

/* ---- keyed numbers ---- */

static uint64_t keyed(const struct net_stack *s, const struct tcp_ep *e, uint16_t lport, uint8_t what)
{
    uint8_t m[13];
    put32(m, e->laddr);
    put32(m + 4, e->raddr);
    put16(m + 8, lport);
    put16(m + 10, e->rport);
    m[12] = what;
    return net_siphash(s->tcp.key, m, sizeof(m));
}

/* Microseconds, modulo 2^32. */
uint32_t tcp_usec(const struct net_stack *s, uint64_t now)
{
    return (uint32_t)(s->env.usec ? s->env.usec(s->env.ctx) : now * 1000);
}

/* RFC 9293 3.4.1 (once RFC 6528): a clock of 4 us and a keyed hash. */
uint32_t tcp_isn(struct net_stack *s, const struct tcp_ep *e, uint64_t now)
{
    uint64_t us = s->env.usec ? s->env.usec(s->env.ctx) : now * 1000;
    return (uint32_t)(us / 4) + (uint32_t)keyed(s, e, e->lport, 1);
}

/* RFC 7323 5.4: the same for a pair of endpoints, so that the timestamps of
 * one connection after another only grow. */
uint32_t tcp_ts_off(struct net_stack *s, const struct tcp_ep *e) { return (uint32_t)keyed(s, e, e->lport, 2); }

/* ---- the table ---- */

static struct tcp_ep **bucket(struct net_stack *s, uint32_t la, uint16_t lp, uint32_t ra, uint16_t rp)
{
    struct tcp_ep k = { .laddr = la, .raddr = ra, .rport = rp };
    return &s->tcp.hash[keyed(s, &k, lp, 0) % TCP_HASH];
}

struct tcp_ep *tcp_find(struct net_stack *s, uint32_t la, uint16_t lp, uint32_t ra, uint16_t rp)
{
    struct tcp_ep *e = *bucket(s, la, lp, ra, rp);
    while (e && (e->laddr != la || e->raddr != ra || e->lport != lp || e->rport != rp))
        e = e->hnext;
    return e;
}

void tcp_hash(struct net_stack *s, struct tcp_ep *e)
{
    struct tcp_ep **b = bucket(s, e->laddr, e->lport, e->raddr, e->rport);
    e->hnext = *b;
    *b = e;
}

void tcp_unhash(struct net_stack *s, struct tcp_ep *e)
{
    struct tcp_ep **at = bucket(s, e->laddr, e->lport, e->raddr, e->rport);
    while (*at && *at != e)
        at = &(*at)->hnext;
    if (*at)
        *at = e->hnext;
}

struct net_tcp *tcp_listener(struct net_stack *s, uint32_t laddr, uint16_t lport, int ifindex)
{
    for (struct net_tcp *c = s->tcp.listeners; c; c = c->aq_next)
        if (c->ep.lport == lport && (!c->ep.laddr || c->ep.laddr == laddr)
            && (!c->ep.ifindex || c->ep.ifindex == ifindex || ifindex == NET_LOOPBACK))
            return c;           /* at most one: see taken */
    return NULL;
}

static void unlisten(struct net_stack *s, struct net_tcp *l)
{
    struct net_tcp **at = &s->tcp.listeners;
    while (*at != l)
        at = &(*at)->aq_next;
    *at = l->aq_next;
    l->aq_next = NULL;
}

/* ---- owners ---- */

static int in_use(const struct tcp_owner *o) { return o->conns || o->syns || o->tws; }

/* The owner's place, a new one if it has none; -1: too many owners. */
static int owner_at(const struct net_stack *s, uint32_t id)
{
    int spare = -1;
    for (int i = 0; i < NET_TCP_OWNERS; i++) {
        if (!in_use(&s->tcp.owner[i]))
            spare = spare < 0 ? i : spare;
        else if (s->tcp.owner[i].id == id)
            return i;
    }
    return spare;
}

void tcp_charge(struct net_stack *s, uint8_t owner, size_t n)
{
    __atomic_fetch_add(&s->tcp.used, n, __ATOMIC_RELAXED);      /* net_keep looks without the lock */
    s->tcp.owner[owner].bytes += n;
}
void tcp_credit(struct net_stack *s, uint8_t owner, size_t n)
{
    __atomic_fetch_sub(&s->tcp.used, n, __ATOMIC_RELAXED);
    s->tcp.owner[owner].bytes -= n;
}

/* What the byte limit counts: with the minimums each full block may take at
 * any time, so that the limit holds without looking at them again. */
static size_t charged(const struct tcp_stack *t, const struct tcp_owner *o)
{
    return o->conns * t->unit + (o->syns + o->tws) * t->small + o->shared;
}

size_t tcp_own_left(const struct net_stack *s, uint8_t owner)
{
    const struct tcp_owner *o = &s->tcp.owner[owner];
    size_t c = charged(&s->tcp, o);
    return o->id == NET_TCP_NO_OWNER ? s->tcp.max : c < s->tcp.own_bytes ? s->tcp.own_bytes - c : 0;
}

/* Ends a closed connection of that owner or (-1) of anybody: one that has
 * delivered all its text if there is one, among equals the one closed longest
 * ago. done: only such a one. 0: there is none. */
static int end_orphan(struct net_stack *s, int owner, int done, uint64_t now)
{
    struct net_tcp *old = NULL;
    for (struct net_tcp *c = s->tcp.all; c; c = c->all_next) {
        if (!(c->flags & F_ORPHAN) || (owner >= 0 && c->ep.owner != owner) || (done && c->tx_len))
            continue;
        if (!old || (!c->tx_len && old->tx_len)
            || (!c->tx_len == !old->tx_len && (uint32_t)now - c->closed_at > (uint32_t)now - old->closed_at))
            old = c;
    }
    if (!old)
        return 0;
    s->tcp.st.orphans_evicted++;
    if (old->state != NET_TCP_TIME_WAIT)
        tcp_send_rst(s, old, now);
    tcp_free(s, old);
    return 1;
}

static int end_time_wait(struct net_stack *s, int owner)
{
    struct tcp_mini *m = s->tcp.tw_head;        /* the oldest first */
    while (m && owner >= 0 && m->ep.owner != owner)
        m = m->next;
    if (!m)
        return 0;
    s->tcp.st.tw_evicted++;
    tcp_mini_free(s, m);
    return 1;
}

/* ---- blocks ---- */

/* A limit from the configuration, at least least and at most all. */
static size_t limit_of(size_t asked, size_t usual, size_t least, size_t all)
{
    size_t n = asked ? asked : usual;
    n = n < least ? least : n;
    return n < all ? n : all;
}

void tcp_init(struct net_stack *s, size_t limit, const struct net_config *cfg)
{
    struct tcp_stack *t = &s->tcp;
    t->next = NET_NEVER;
    s->env.random(s->env.ctx, t->key, sizeof(t->key));
    s->env.random(s->env.ctx, t->port_next, sizeof(t->port_next));
    if (limit < NET_TCP_MIN)
        return;
    s->pool.limit += limit;
    t->max = limit;
    /* Half for control blocks with their minimums, 1/16 for the small
     * blocks, the rest is shared by the buffers. */
    t->unit = pb_raw_cost(&s->pool, sizeof(struct net_tcp)) + tcp_min(s, RX) + tcp_min(s, TX);
    t->small = pb_raw_cost(&s->pool, sizeof(struct tcp_mini));
    size_t n = limit / 2 / t->unit, k = limit / 32 / t->small;
    t->conn_max = n < NET_TCP_CONNS ? (uint32_t)n : NET_TCP_CONNS;
    t->reserve = cfg && cfg->tcp_reserve ? t->conn_max / cfg->tcp_reserve : 0;
    t->syn_max = k < 256 ? (uint32_t)k : 256;
    t->tw_max = k < 1024 ? (uint32_t)k : 1024;
    t->shared_max = limit - t->conn_max * t->unit - (t->syn_max + t->tw_max) * t->small;
    size_t all = t->syn_max + t->tw_max;
    t->own_conns = (uint32_t)limit_of(cfg ? cfg->tcp_owner_conns : 0, t->conn_max * 3 / 8, 1, t->conn_max);
    t->own_small = (uint32_t)limit_of(cfg ? cfg->tcp_owner_small : 0, all * 3 / 8, 2, all);
    t->own_syns = min32(t->own_small / 2, max32(t->syn_max * 3 / 8, 1));
    t->own_bytes = limit_of(cfg ? cfg->tcp_owner_bytes : 0, limit / 2, t->unit, limit);
}

/* Would there be a place for one more full block if all went that may be
 * ended for it? */
static int could_have_room(const struct net_stack *s, uint8_t owner, int how, uint32_t cap)
{
    const struct tcp_stack *t = &s->tcp;
    const struct tcp_owner *o = &t->owner[owner];
    size_t own = o->tws * t->small;
    uint32_t closed = 0;
    for (const struct net_tcp *c = t->all; c; c = c->all_next) {
        if (!(c->flags & F_ORPHAN))
            continue;
        closed++;
        if (c->ep.owner == owner)
            own += t->unit + tcp_beyond(s, RX, c->used[RX]) + tcp_beyond(s, TX, c->used[TX]);
    }
    if (o->id != NET_TCP_NO_OWNER
        && ((o->conns >= t->own_conns && !o->closed) || charged(t, o) + t->unit - own > t->own_bytes))
        return NET_EDQUOT;
    return t->conns - (how == OPEN_OUTSIDE ? o->closed : closed) >= cap ? NET_ENOSPC : NET_OK;
}

int tcp_new(struct net_stack *s, uint8_t owner, int how, struct net_tcp **out, uint64_t now)
{
    struct tcp_stack *t = &s->tcp;
    struct tcp_owner *o = &t->owner[owner];
    uint32_t cap = t->conn_max - (how == OPEN_RESERVED ? 0 : t->reserve);
    int limited = o->id != NET_TCP_NO_OWNER, e = could_have_room(s, owner, how, cap);
    if (e)
        return e;
    /* The memory first: nothing ends for a block that then cannot be had. */
    struct net_tcp *c = pb_raw_take(&s->pool, sizeof(*c), 0);
    if (!c)
        return NET_ENOMEM;
    /* The check above makes sure that these find enough; if they ever did not
     * they must not turn for ever. */
    int found = 1;
    while (found && limited && o->conns >= t->own_conns)
        found = end_orphan(s, owner, 0, now);
    /* TIME-WAITs before text that is still on its way. */
    while (found && limited && charged(t, o) + t->unit > t->own_bytes)
        found = end_orphan(s, owner, 1, now) || end_time_wait(s, owner) || end_orphan(s, owner, 0, now);
    while (found && t->conns >= cap)
        found = end_orphan(s, how == OPEN_OUTSIDE ? owner : -1, 0, now);
    if (!found) {
        pb_raw_give(&s->pool, c, sizeof(*c));
        return NET_ENOSPC;
    }
    memset(c, 0, sizeof(*c));
    c->ep.owner = owner;
    tcp_charge(s, owner, pb_raw_cost(&s->pool, sizeof(*c)));
    t->conns++;
    o->conns++;
    c->all_next = t->all;
    t->all = c;
    c->ep.kind = EP_FULL;
    c->ep.ttl = 64;
    c->t_at = c->rto_at = c->t_ack = c->t_misc = NET_NEVER;
    c->rto = NET_TCP_RTO_INIT_MS;
    c->min_cur = c->min_prev = 0xffffffffu;
    c->pmtu = 65535;
    c->maxsent = c->maxacked = 68;
    c->peer_mss = c->mss = 536;
    c->reo_mult = 1;
    c->user_ms = NET_TCP_USER_MS;
    c->keepidle_s = NET_TCP_IDLE_S;
    c->keepintvl_s = NET_TCP_INTVL_S;
    c->keepcnt = NET_TCP_KEEP_PROBES;
    /* A window is a promise, but one made to everybody at once could not be
     * kept: what cannot be held after all is dropped and comes again. With a
     * quarter for each buffer it takes several busy connections for that. */
    size_t most = t->shared_max / 4;
    c->sndbuf = c->rcvbuf = most < NET_TCP_BUF_MIN ? NET_TCP_BUF_MIN
                            : most < NET_TCP_BUF_MAX ? (uint32_t)most : NET_TCP_BUF_MAX;
    *out = c;
    return NET_OK;
}

/* What a caller between get and put still works on stays until put. */
static void free_tx(struct net_stack *s, struct net_tcp *c)
{
    c->tx_len = 0;
    if (!(c->flags & F_TX_HELD))
        tb_cut(s, c, TX, 0);
    c->seg_n = 0;
    c->sacked = c->lost = c->sacked_n = 0;
    tcp_seg_free(s, c);
}
static void free_rx(struct net_stack *s, struct net_tcp *c)
{
    c->rx_len = 0;
    if (c->ooo)
        tcp_give(s, c, RX, c->ooo, sizeof(*c->ooo));
    c->ooo = NULL;
    if (!(c->flags & F_RX_HELD))
        tb_cut(s, c, RX, 0);
}

/* The buffers wait at a listener: out of its list. */
static void leave_queue(struct net_tcp *c)
{
    struct net_tcp *l = c->listener, *before = NULL;
    if (!l)
        return;
    for (struct net_tcp *q = l->x.l.head; q && q != c; q = q->aq_next)
        before = q;
    if (before)
        before->aq_next = c->aq_next;
    else
        l->x.l.head = c->aq_next;
    if (l->x.l.tail == c)
        l->x.l.tail = before;
    l->x.l.n--;
    c->listener = NULL;
    c->aq_next = NULL;
}

void tcp_free(struct net_stack *s, struct net_tcp *c)
{
    c->flags &= ~(uint32_t)(F_TX_HELD | F_RX_HELD);
    if (c->state == NET_TCP_LISTEN)
        unlisten(s, c);
    leave_queue(c);
    free_tx(s, c);
    free_rx(s, c);
    tcp_unhash(s, &c->ep);
    struct net_tcp **at = &s->tcp.all;
    while (*at != c)
        at = &(*at)->all_next;
    *at = c->all_next;
    s->tcp.conns--;
    s->tcp.owner[c->ep.owner].conns--;
    s->tcp.owner[c->ep.owner].closed -= !!(c->flags & F_ORPHAN);
    tcp_credit(s, c->ep.owner, pb_raw_cost(&s->pool, sizeof(*c)));
    pb_raw_give(&s->pool, c, sizeof(*c));
}

void tcp_wake(struct net_tcp *c)
{
    if (c->ready)
        c->ready(c->ready_ctx);
}

static void stop_timers(struct net_tcp *c)
{
    c->tkind = T_NONE;
    c->t_at = c->rto_at = c->t_misc = NET_NEVER;
}

void tcp_done(struct net_stack *s, struct net_tcp *c, int err)
{
    if ((c->flags & F_ORPHAN) || c->listener) {     /* no program has it (yet) */
        tcp_free(s, c);
        return;
    }
    tcp_unhash(s, &c->ep);
    stop_timers(c);
    free_tx(s, c);
    if (err) {
        c->error = (int8_t)err;
        free_rx(s, c);
    }
    c->state = NET_TCP_CLOSED;
    c->t_ack = NET_NEVER;
    c->flags &= ~(uint32_t)(F_ACK_NOW | F_ACK_SOON);
    tcp_wake(c);
}

/* ---- small blocks ---- */

static void mini_link(struct net_stack *s, struct tcp_mini *m)
{
    struct tcp_mini **head = m->ep.kind == EP_SYN ? &s->tcp.syn_head : &s->tcp.tw_head;
    struct tcp_mini **tail = m->ep.kind == EP_SYN ? &s->tcp.syn_tail : &s->tcp.tw_tail;
    m->next = NULL;
    m->prev = *tail;
    if (*tail)
        (*tail)->next = m;
    else
        *head = m;
    *tail = m;
    tcp_due(s, m->deadline);
}

static void mini_unlink(struct net_stack *s, struct tcp_mini *m)
{
    struct tcp_mini **head = m->ep.kind == EP_SYN ? &s->tcp.syn_head : &s->tcp.tw_head;
    struct tcp_mini **tail = m->ep.kind == EP_SYN ? &s->tcp.syn_tail : &s->tcp.tw_tail;
    *(m->prev ? &m->prev->next : head) = m->next;
    *(m->next ? &m->next->prev : tail) = m->prev;
}

/* For a handshake only what is free, at most half of the owner's small blocks
 * and 3/8 of all handshakes there can be: it ends nothing (only when it is
 * complete may it take the place of a closed connection of the same owner,
 * see tcp_new). For the end of a connection the owner's oldest makes room, and
 * when the whole table is full and it has none there, the oldest of all: it
 * has waited longest. */
struct tcp_mini *tcp_mini_new(struct net_stack *s, int kind, uint8_t owner)
{
    struct tcp_stack *t = &s->tcp;
    struct tcp_owner *o = &t->owner[owner];
    int limited = o->id != NET_TCP_NO_OWNER, full = limited && o->syns + o->tws >= t->own_small;
    if (kind == EP_SYN) {
        if (t->syns >= t->syn_max || full
            || (limited && (o->syns >= t->own_syns || charged(t, o) + t->small > t->own_bytes)))
            return NULL;
    } else {
        if (!t->tw_max || (full && !end_time_wait(s, owner)))
            return NULL;        /* the full block stays: the owner has it already */
        if (t->tws >= t->tw_max && !end_time_wait(s, owner))
            end_time_wait(s, -1);
    }
    struct tcp_mini *m = pb_raw_take(&s->pool, sizeof(*m), 0);
    if (!m)
        return NULL;
    memset(m, 0, sizeof(*m));
    return m;
}

/* m is filled in, its owner too: into the table, the list of its kind and
 * the owner's account. */
void tcp_mini_add(struct net_stack *s, struct tcp_mini *m)
{
    struct tcp_owner *o = &s->tcp.owner[m->ep.owner];
    tcp_charge(s, m->ep.owner, pb_raw_cost(&s->pool, sizeof(*m)));
    if (m->ep.kind == EP_SYN) {
        s->tcp.syns++;
        o->syns++;
        m->listener->x.l.syns++;
    } else {
        s->tcp.tws++;
        o->tws++;
    }
    tcp_hash(s, &m->ep);
    mini_link(s, m);
}

void tcp_mini_free(struct net_stack *s, struct tcp_mini *m)
{
    struct tcp_owner *o = &s->tcp.owner[m->ep.owner];
    if (m->ep.kind == EP_SYN) {
        s->tcp.syns--;
        o->syns--;
        m->listener->x.l.syns--;
    } else {
        s->tcp.tws--;
        o->tws--;
    }
    tcp_unhash(s, &m->ep);
    mini_unlink(s, m);
    tcp_credit(s, m->ep.owner, pb_raw_cost(&s->pool, sizeof(*m)));
    pb_raw_give(&s->pool, m, sizeof(*m));
}

void tcp_mini_restart(struct net_stack *s, struct tcp_mini *m, uint64_t now)
{
    mini_unlink(s, m);
    m->deadline = now + 2 * NET_TCP_MSL_MS;
    mini_link(s, m);
}

/* TIME-WAIT, or FIN-WAIT-2 with nobody to read: with no program holding it a
 * small block will do; without memory for one the big one stays as it is. */
void tcp_wind_down(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    int tw = c->state == NET_TCP_TIME_WAIT;
    struct tcp_mini *m = c->flags & F_ORPHAN ? tcp_mini_new(s, tw ? EP_TW : EP_FIN2, c->ep.owner) : NULL;
    if (!m) {
        if (!(c->flags & F_WOUND)) {    /* what arrives meanwhile does not make it longer */
            stop_timers(c);
            c->t_misc = now + 2 * NET_TCP_MSL_MS;
            c->flags |= F_WOUND;
        }
        tcp_due(s, c->t_misc);
        return;
    }
    m->ep = c->ep;
    m->ep.kind = tw ? EP_TW : EP_FIN2;
    m->snd_nxt = c->nxt;
    m->rcv_nxt = c->rcv_nxt;
    m->ts_recent = c->ts_recent;
    m->ts_off = c->ts_off;
    m->wnd = c->rcv_adv - c->rcv_nxt;
    m->rcv_shift = c->rcv_shift;
    m->flags = c->opts;
    m->deadline = now + 2 * NET_TCP_MSL_MS;
    tcp_mini_add(s, m);         /* before c goes: the owner's place must not fall free between them */
    tcp_free(s, c);
}

/* RFC 5961 7, for each connection by itself: a shared count could be read by
 * a stranger who asks for challenges on a connection of his own. */
int tcp_challenge_ok(struct net_stack *s, struct tcp_ep *e, uint64_t now)
{
    if (!e->ch_n || (uint32_t)now - e->ch_at >= 5000) {
        e->ch_at = (uint32_t)now;
        e->ch_n = 0;
    }
    if (e->ch_n >= NET_TCP_CHALLENGES) {
        s->tcp.st.challenge_limited++;
        return 0;
    }
    e->ch_n++;
    s->tcp.st.challenge++;
    return 1;
}

/* ---- time ---- */

static void syn_timer(struct net_stack *s, struct tcp_mini *m, uint64_t now)
{
    if (m->tries >= NET_TCP_SYNACKS) {
        s->tcp.st.syn_expired++;
        tcp_mini_free(s, m);
        return;
    }
    m->tries++;
    m->deadline = now + ((uint64_t)NET_TCP_RTO_INIT_MS << m->tries);
    s->tcp.st.retransmits++;
    tcp_mini_synack(s, m, (uint32_t)now + m->ts_off, now);
}

/* Its programs are gone: 5 minutes, and then as long as it gets on. A peer
 * that takes a byte now and then could keep the memory for months. 1: gone. */
static int orphan_timer(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    /* It goes off for the first time a minute before that: then it only
     * notes how far things are. */
    if ((uint32_t)now - c->closed_at >= NET_TCP_ORPHAN_LIFE_MS && c->una - c->mark < NET_TCP_ORPHAN_RATE) {
        s->tcp.st.timeouts++;
        tcp_send_rst(s, c, now);
        tcp_done(s, c, 0);
        return 1;
    }
    c->mark = c->una;
    c->t_misc = now + 60000;
    return 0;
}

/* Keepalive, and the last wait of a connection. 1: c is gone. */
static int misc_timer(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    c->t_misc = NET_NEVER;
    if (c->state == NET_TCP_TIME_WAIT || (c->state == NET_TCP_FIN_WAIT_2 && (c->flags & F_ORPHAN))) {
        tcp_done(s, c, 0);
        return 1;
    }
    if (c->flags & F_ORPHAN)
        return orphan_timer(s, c, now);
    if (!(c->flags & F_KEEP) || c->state < NET_TCP_ESTABLISHED)
        return 0;
    uint64_t idle = (uint32_t)now - c->last_rx, want = (uint64_t)c->keepidle_s * 1000;
    if (c->seg_n || c->tx_len) {        /* the other timers look after it (MUST-26) */
        c->t_misc = now + want;
    } else if (idle < want) {
        c->t_misc = now + (want - idle);
    } else if (c->probes >= c->keepcnt) {
        s->tcp.st.timeouts++;
        tcp_send_rst(s, c, now);
        tcp_done(s, c, c->soft_error ? c->soft_error : NET_ETIMEDOUT);
        return 1;
    } else {
        c->probes++;
        tcp_send_keepalive(s, c, now);
        c->t_misc = now + (uint64_t)c->keepintvl_s * 1000;
    }
    return 0;
}

void tcp_tick(struct net_stack *s, uint64_t now)
{
    struct tcp_stack *t = &s->tcp;
    if (now < t->next)
        return;
    t->next = NET_NEVER;
    while (t->tw_head && t->tw_head->deadline <= now)
        tcp_mini_free(s, t->tw_head);
    for (struct tcp_mini *m = t->syn_head, *n; m; m = n) {
        n = m->next;
        if (m->deadline <= now)
            syn_timer(s, m, now);
    }
    for (struct net_tcp *c = t->all, *n; c; c = n) {
        n = c->all_next;        /* a timer can free its own connection, no other */
        if (c->t_ack <= now) {
            c->t_ack = NET_NEVER;
            if (c->flags & (F_ACK_SOON | F_ACK_NOW))
                tcp_send_ack(s, c, now);
        }
        if (c->t_misc <= now && misc_timer(s, c, now))
            continue;
        if (c->t_at <= now)
            tcp_timer(s, c, now);
    }
    if (t->tw_head)
        tcp_due(s, t->tw_head->deadline);
    for (struct tcp_mini *m = t->syn_head; m; m = m->next)
        tcp_due(s, m->deadline);
    for (struct net_tcp *c = t->all; c; c = c->all_next) {
        tcp_due(s, c->t_ack);
        tcp_due(s, c->t_misc);
        tcp_due(s, c->t_at);
    }
}

void tcp_free_all(struct net_stack *s)
{
    while (s->tcp.syn_head)
        tcp_mini_free(s, s->tcp.syn_head);
    while (s->tcp.tw_head)
        tcp_mini_free(s, s->tcp.tw_head);
    while (s->tcp.all)
        tcp_free(s, s->tcp.all);
}

/* ---- ICMP ---- */

/* RFC 1191 7.1, table 7-1: for routers that do not say. */
static uint32_t plateau(uint32_t total)
{
    static const uint16_t t[] = { 32000, 17914, 8166, 4352, 2002, 1492, 1006, 508, 296 };
    for (uint32_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (t[i] < total)
            return t[i];
    return 68;
}

void tcp_icmp(struct net_stack *s, const uint8_t *ip, size_t len, const struct net_sock_err *e,
              uint32_t arrived, int ifindex, uint64_t now)
{
    size_t hlen = len >= IP_HLEN ? (size_t)(ip[0] & 15) * 4 : 0;
    if (hlen < IP_HLEN || len < hlen + 8 || ip[0] >> 4 != 4 || ip[9] != IP_TCP || (get16(ip + 6) & IP_OFFMASK))
        return;
    uint32_t src = get32(ip + 12), dst = get32(ip + 16), seq = get32(ip + hlen + 4);
    if (src != arrived || (ip_is_loop(src) && ifindex != NET_LOOPBACK))
        return;
    struct tcp_ep *p = tcp_find(s, src, get16(ip + hlen), dst, get16(ip + hlen + 2));
    struct net_tcp *c = p && p->kind == EP_FULL ? (struct net_tcp *)p : NULL;
    /* It must quote something that is on its way (RFC 5927 4.1). */
    if (!c || (p->ifindex && p->ifindex != ifindex) || before(seq, c->una) || !before(seq, c->nxt)) {
        s->tcp.st.icmp_ignored++;
        return;
    }
    if (e->icmp_type == 3 && e->icmp_code == 4) {
        uint32_t total = get16(ip + 2), mtu = e->mtu ? e->mtu : plateau(total);
        if (mtu < 68 || mtu >= total || mtu > c->maxsent || mtu >= c->pmtu || c->state < NET_TCP_ESTABLISHED) {
            s->tcp.st.icmp_ignored++;
        } else if (mtu >= c->maxacked) {        /* RFC 5927 7.2: nothing that large ever arrived */
            tcp_lower_pmtu(s, c, mtu, now);
            tcp_output(s, c, now);
        } else {
            c->icmp_mtu = (uint16_t)mtu;        /* believed only if the segment then times out */
            c->icmp_seq = seq;
        }
        return;
    }
    if (c->state == NET_TCP_SYN_SENT && e->icmp_type == 3 && (e->icmp_code == 2 || e->icmp_code == 3)) {
        tcp_done(s, c, e->err); /* nobody there */
        return;
    }
    c->soft_error = (int8_t)e->err;     /* told when it fails for good (RFC 9293 3.9.2.2, RFC 5927 5.2) */
}

void tcp_unsent(struct net_stack *s, uint32_t src, uint32_t dst, const uint8_t *t, const struct net_sock_err *e)
{
    struct tcp_ep *p = tcp_find(s, src, get16(t), dst, get16(t + 2));
    struct net_tcp *c = p && p->kind == EP_FULL ? (struct net_tcp *)p : NULL;
    if (!c)
        return;
    c->soft_error = (int8_t)e->err;
    if (c->state == NET_TCP_SYN_SENT && e->err != NET_ENOMEM)
        tcp_done(s, c, e->err); /* our own neighbour does not answer: no need to try for minutes */
}

/* ---- the interface ---- */

static void leave(struct net_stack *s, uint64_t now)
{
    net_finish(s, now);
    net_unlock(s);
}

static int open_for(struct net_stack *s, uint32_t owner, int how, struct net_tcp **out, uint64_t now)
{
    *out = NULL;
    net_lock(s);
    int at = owner_at(s, owner);
    if (at >= 0 && !in_use(&s->tcp.owner[at]))
        s->tcp.owner[at].id = owner;
    int e = at < 0 ? NET_ENOSPC : tcp_new(s, (uint8_t)at, how, out, now);
    leave(s, now);
    return e;
}

int net_tcp_open(struct net_stack *s, uint32_t owner, struct net_tcp **out, uint64_t now)
{
    return open_for(s, owner, OPEN_USUAL, out, now);
}

int net_tcp_open_reserved(struct net_stack *s, uint32_t owner, struct net_tcp **out, uint64_t now)
{
    return open_for(s, owner, OPEN_RESERVED, out, now);
}

void net_tcp_owner_get(struct net_stack *s, uint32_t owner, struct net_tcp_owner *out)
{
    const struct tcp_stack *t = &s->tcp;
    memset(out, 0, sizeof(*out));
    net_lock(s);
    int at = owner_at(s, owner);
    int limited = owner != NET_TCP_NO_OWNER;
    out->conn_max = limited ? t->own_conns : t->conn_max;
    out->small_max = limited ? t->own_small : t->syn_max + t->tw_max;
    out->byte_max = limited ? t->own_bytes : t->max;
    if (at >= 0 && in_use(&t->owner[at])) {
        const struct tcp_owner *o = &t->owner[at];
        out->conns = o->conns;
        out->closed = o->closed;
        out->handshakes = o->syns;
        out->time_waits = o->tws;
        out->bytes = o->bytes;
        out->charged = charged(t, o);
    }
    net_unlock(s);
}

void net_tcp_notify(struct net_stack *s, struct net_tcp *c, void (*ready)(void *), void *ctx)
{
    net_lock(s);
    c->ready = ready;
    c->ready_ctx = ctx;
    net_unlock(s);
}

/* Does another handle own this port? Connections that came from a listener
 * and those no program holds do not count. */
static int taken(const struct net_stack *s, const struct net_tcp *c, uint32_t addr, uint16_t port)
{
    for (const struct net_tcp *o = s->tcp.all; o; o = o->all_next)
        if (o != c && o->ep.lport == port && !(o->flags & (F_ACCEPTED | F_ORPHAN))
            && (!o->ep.laddr || !addr || o->ep.laddr == addr)
            && (!o->ep.ifindex || !c->ep.ifindex || o->ep.ifindex == c->ep.ifindex))
            return 1;
    return 0;
}

static int bind_port(struct net_stack *s, struct net_tcp *c, uint32_t addr, uint16_t port)
{
    if (!port) {                /* RFC 6056 algorithm 1, as with UDP */
        uint32_t span = 65536 - NET_EPHEMERAL_LO, r;
        s->env.random(s->env.ctx, &r, sizeof(r));
        for (uint32_t i = 0; i < span; i++) {       /* ends after at most NET_TCP_CONNS ports in use */
            port = (uint16_t)(NET_EPHEMERAL_LO + (r % span + i) % span);
            if (!taken(s, c, addr, port))
                break;
        }
    }
    if (taken(s, c, addr, port))
        return NET_EADDRINUSE;
    c->ep.laddr = addr;
    c->ep.lport = port;
    return NET_OK;
}

int net_tcp_bind(struct net_stack *s, struct net_tcp *c, const struct net_addr *a, uint16_t port)
{
    if (a && a->family != NET_AF_INET4)
        return NET_EINVAL;
    uint32_t addr = a ? a->u.v4 : 0;
    net_lock(s);
    int e = NET_EINVAL;
    if (c->state == NET_TCP_CLOSED && !c->ep.lport)
        e = addr && !ip_is_loop(addr) && !net_is_local(s, addr) ? NET_EADDRNOTAVAIL : bind_port(s, c, addr, port);
    net_unlock(s);
    return e;
}

int net_tcp_listen(struct net_stack *s, struct net_tcp *c, int backlog)
{
    net_lock(s);
    int e = NET_OK;
    if (c->state != NET_TCP_LISTEN && (c->state != NET_TCP_CLOSED || c->ep.rport))
        e = NET_EINVAL;
    else if (!c->ep.lport)
        e = bind_port(s, c, 0, 0);
    if (!e) {
        if (c->state != NET_TCP_LISTEN) {
            c->aq_next = s->tcp.listeners;
            s->tcp.listeners = c;
        }
        c->x.l.backlog = backlog < 1 ? 1 : backlog > NET_TCP_BACKLOG_MAX ? NET_TCP_BACKLOG_MAX : (uint32_t)backlog;
        c->state = NET_TCP_LISTEN;
    }
    net_unlock(s);
    return e;
}

int net_tcp_accept(struct net_stack *s, struct net_tcp *l, struct net_tcp **out)
{
    net_lock(s);
    *out = l->state == NET_TCP_LISTEN ? l->x.l.head : NULL;
    if (*out)
        leave_queue(*out);
    int e = *out ? NET_OK : l->state == NET_TCP_LISTEN ? NET_EAGAIN : NET_EINVAL;
    net_unlock(s);
    return e;
}

void net_tcp_unaccept(struct net_stack *s, struct net_tcp *l, struct net_tcp *c, uint64_t now)
{
    net_lock(s);
    if (l->state != NET_TCP_LISTEN || c->state == NET_TCP_CLOSED) {
        if (c->state != NET_TCP_CLOSED && c->state != NET_TCP_TIME_WAIT)
            tcp_send_rst(s, c, now);
        tcp_free(s, c);
    } else {
        c->ready = NULL;
        c->listener = l;
        c->aq_next = l->x.l.head;
        l->x.l.head = c;
        if (!l->x.l.tail)
            l->x.l.tail = c;
        l->x.l.n++;
        tcp_wake(l);
    }
    leave(s, now);
}

/* RFC 6056 algorithm 4: a keyed offset for each peer, and one of 16 counters. */
static int pick_port(struct net_stack *s, struct net_tcp *c)
{
    uint32_t span = 65536 - NET_EPHEMERAL_LO;
    uint64_t h = keyed(s, &c->ep, 0, 3);
    uint16_t *next = &s->tcp.port_next[h >> 60];
    for (uint32_t i = 0; i < span; i++) {   /* ends after at most as many as there are endpoints */
        uint16_t port = (uint16_t)(NET_EPHEMERAL_LO + ((uint32_t)h + (*next)++) % span);
        if (!taken(s, c, c->ep.laddr, port) && !tcp_find(s, c->ep.laddr, port, c->ep.raddr, c->ep.rport)) {
            c->ep.lport = port;
            return NET_OK;
        }
    }
    return NET_EADDRINUSE;
}

static int connect_locked(struct net_stack *s, struct net_tcp *c, uint32_t dst, uint16_t port, uint64_t now)
{
    if (c->error) {
        int e = c->error;
        c->error = 0;
        return e;
    }
    if (c->state == NET_TCP_SYN_SENT || c->state == NET_TCP_SYN_RCVD)
        return NET_EALREADY;
    if (c->state == NET_TCP_LISTEN)
        return NET_EINVAL;
    if (c->state != NET_TCP_CLOSED)
        return NET_EISCONN;
    if (c->ep.rport)
        return NET_EINVAL;      /* it was: a handle is for one connection */
    struct ip4_path p;
    int e = ip4_path(s, dst, c->ep.ifindex, c->ep.laddr, &p);
    if (e)
        return e;
    if (p.bcast)
        return NET_EACCES;
    struct tcp_ep was = c->ep;
    c->ep.laddr = p.src;
    c->ep.raddr = dst;
    c->ep.rport = port;
    if (!was.lport)
        e = pick_port(s, c);
    else if (tcp_find(s, p.src, was.lport, dst, port))
        e = NET_EADDRINUSE;
    if (e) {
        c->ep = was;
        return e;
    }
    tcp_hash(s, &c->ep);
    c->state = NET_TCP_SYN_SENT;
    c->iss = c->una = tcp_isn(s, &c->ep, now);
    c->nxt = c->iss + 1;
    c->ts_off = tcp_ts_off(s, &c->ep);
    c->rcv_shift = tcp_shift(c->rcvbuf);
    c->stall = c->last_rx = (uint32_t)now;
    c->syn_us = tcp_usec(s, now);
    tcp_send_syn(s, c, now);
    tcp_arm(c, s, now, 1);
    return NET_EINPROGRESS;
}

int net_tcp_connect(struct net_stack *s, struct net_tcp *c, const struct net_addr *a, uint16_t port, uint64_t now)
{
    if (!a || a->family != NET_AF_INET4 || !a->u.v4 || !port)
        return NET_EINVAL;
    net_lock(s);
    int e = connect_locked(s, c, a->u.v4, port, now);
    leave(s, now);
    return e;
}

/* Will send take a byte now? Not a guess: the record and the chunk that it
 * needs are there afterwards. */
static int takes_text(struct net_stack *s, struct net_tcp *c)
{
    return c->sndbuf > c->tx_len && tcp_seg_room(s, c) && tb_need(s, c, TX, c->tx_len);
}

int tcp_writable(struct net_stack *s, struct net_tcp *c)
{
    /* With nothing queued always: no acknowledgement would wake it. */
    return !c->tx_len || (tcp_tx_space(s, c) >= min32(c->sndbuf / 4, 2 * TCP_CHUNK) && takes_text(s, c));
}

void tcp_out_event(struct net_stack *s, struct net_tcp *c)
{
    if (!(c->flags & F_OUT_WAIT) || !tcp_writable(s, c))
        return;
    c->flags &= ~(uint32_t)F_OUT_WAIT;
    tcp_wake(c);
}

/* Can the program send now? NET_OK, or why not. later: an error stays. */
static int send_state(struct net_tcp *c, int later)
{
    if (c->error) {
        int e = c->error;
        if (!later)
            c->error = 0;
        return e;
    }
    if (c->state == NET_TCP_SYN_SENT || c->state == NET_TCP_SYN_RCVD)
        return c->flags & F_FIN ? NET_EPIPE : NET_EAGAIN;
    if (c->state == NET_TCP_LISTEN || !c->ep.rport)
        return NET_ENOTCONN;
    if ((c->state != NET_TCP_ESTABLISHED && c->state != NET_TCP_CLOSE_WAIT) || (c->flags & F_FIN))
        return NET_EPIPE;
    return NET_OK;
}

static long send_get(struct net_stack *s, struct net_tcp *c, size_t n, struct net_span *v, int nv, int later)
{
    int e = c->flags & F_TX_HELD ? NET_EALREADY : send_state(c, later);
    if (e || !n)
        return e;
    uint32_t room = c->sndbuf > c->tx_len ? c->sndbuf - c->tx_len : 0, got = 0;
    if (n > room)
        n = room;
    if (!takes_text(s, c))
        n = 0;                  /* also for want of a record: text without one would wait for ever */
    for (int i = 0; i < nv; i++) {
        v[i].n = 0;
        if (got >= n || !tb_need(s, c, TX, c->tx_len + got))
            continue;
        v[i].n = min32(tb_span(&c->tx, c->tx_len + got, &v[i].p), (uint32_t)n - got);
        got += v[i].n;
    }
    if (!got) {
        if (!c->tx_len)
            return NET_ENOMEM;
        c->flags |= F_OUT_WAIT;
        return NET_EAGAIN;
    }
    c->flags |= F_TX_HELD;
    return got;
}

/* How many of the n bytes were taken over. */
static uint32_t send_put(struct net_stack *s, struct net_tcp *c, uint32_t n, int more, uint64_t now)
{
    c->flags &= ~(uint32_t)F_TX_HELD;
    if (c->flags & F_FIN || (c->state != NET_TCP_ESTABLISHED && c->state != NET_TCP_CLOSE_WAIT))
        n = 0;                  /* it ended meanwhile */
    uint32_t have = 0;
    uint8_t *p;
    for (uint32_t k; have < n && (k = tb_span(&c->tx, c->tx_len + have, &p)); have += k)
        ;
    n = min32(n, have);
    c->tx_len += n;
    tb_cut(s, c, TX, c->tx_len);
    tcp_tx_idle(s, c);
    /* In a full buffer nothing can follow, whatever the program has: what is
     * there goes now, or only a timer would move it. */
    if (more && !tcp_tx_space(s, c))
        more = 0;
    c->flags = (c->flags & ~(uint32_t)F_MORE) | (more ? F_MORE : 0);
    if (n || !more)
        tcp_output(s, c, now);
    return n;
}

long net_tcp_send_get(struct net_stack *s, struct net_tcp *c, size_t n, struct net_span *v, int nv, int later)
{
    net_lock(s);
    long r = send_get(s, c, n, v, nv, later);
    net_unlock(s);
    return r;
}

uint32_t net_tcp_send_put(struct net_stack *s, struct net_tcp *c, uint32_t n, int more, uint64_t now)
{
    net_lock(s);
    n = send_put(s, c, n, more, now);
    leave(s, now);
    return n;
}

long net_tcp_send(struct net_stack *s, struct net_tcp *c, const void *buf, size_t n, int more, uint64_t now)
{
    const uint8_t *from = buf;
    size_t done = 0;
    long r = 0;
    net_lock(s);
    do {
        struct net_span v[4];
        r = send_get(s, c, n - done, v, 4, done != 0);
        if (r <= 0)
            break;
        uint32_t k = 0;
        for (int i = 0; i < 4; k += v[i++].n)
            if (v[i].n)
                memcpy(v[i].p, from + done + k, v[i].n);
        done += k;
        send_put(s, c, k, more || done < n, now);
    } while (done < n);
    if (done && done < n)
        send_put(s, c, 0, more, now);   /* it ends here after all */
    leave(s, now);
    return done ? (long)done : r;
}

static long recv_get(struct net_stack *s, struct net_tcp *c, size_t n, struct net_span *v, int nv)
{
    (void)s;
    if (c->flags & F_RX_HELD)
        return NET_EALREADY;
    if (!c->rx_len) {
        if (c->error) {
            int e = c->error;
            c->error = 0;
            return e;
        }
        if (c->state == NET_TCP_LISTEN || !c->ep.rport)
            return NET_ENOTCONN;
        return c->state == NET_TCP_CLOSED || (c->flags & (F_EOF | F_RD_SHUT)) ? 0 : NET_EAGAIN;
    }
    uint32_t got = 0, want = n < c->rx_len ? (uint32_t)n : c->rx_len;
    if (!want)
        return 0;
    for (int i = 0; i < nv; i++) {
        v[i].n = got < want ? min32(tb_span(&c->rx, got, &v[i].p), want - got) : 0;
        got += v[i].n;
    }
    c->flags |= F_RX_HELD;
    return got;
}

/* Tells the peer of the room there is, in steps worth a segment, and at once
 * if it may be waiting for it. */
static void tell_window(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (c->state < NET_TCP_ESTABLISHED || (c->flags & F_EOF))
        return;
    uint32_t more = tcp_window(s, c) - c->rcv_adv, open = c->rcv_adv - c->rcv_nxt;
    if (more >= 2u * c->mss || more >= c->rcvbuf / 2 || (more && open < c->mss))
        tcp_send_ack(s, c, now);
}

static void recv_put(struct net_stack *s, struct net_tcp *c, uint32_t n, uint64_t now)
{
    c->flags &= ~(uint32_t)F_RX_HELD;
    n = min32(n, c->rx_len);
    tb_drop(s, c, RX, n);
    c->rx_len -= n;
    if (!c->rx_len && !c->ooo)
        tb_cut(s, c, RX, 0);
    if (n)
        tell_window(s, c, now);
}

long net_tcp_recv_get(struct net_stack *s, struct net_tcp *c, size_t n, struct net_span *v, int nv)
{
    net_lock(s);
    long r = recv_get(s, c, n, v, nv);
    net_unlock(s);
    return r;
}

void net_tcp_recv_put(struct net_stack *s, struct net_tcp *c, uint32_t n, uint64_t now)
{
    net_lock(s);
    recv_put(s, c, n, now);
    leave(s, now);
}

long net_tcp_recv(struct net_stack *s, struct net_tcp *c, void *buf, size_t n, int peek, uint64_t now)
{
    uint8_t *to = buf;
    size_t done = 0;
    long r;
    net_lock(s);
    if (peek) {
        struct net_span v;
        r = recv_get(s, c, n, &v, 1);
        if (r > 0) {
            r = min32((uint32_t)(n < c->rx_len ? n : c->rx_len), c->rx_len);
            tb_copy(&c->rx, 0, to, (uint32_t)r);
            c->flags &= ~(uint32_t)F_RX_HELD;
        }
        leave(s, now);
        return r;
    }
    do {
        struct net_span v[4];
        if (done && !c->rx_len)
            break;              /* what comes after the data is for the next call */
        r = recv_get(s, c, n - done, v, 4);
        if (r <= 0)
            break;
        for (int i = 0; i < 4; done += v[i++].n)
            if (v[i].n)
                memcpy(to + done, v[i].p, v[i].n);
        recv_put(s, c, (uint32_t)r, now);
    } while (done < n);
    leave(s, now);
    return done ? (long)done : r;
}

/* The program is done writing: FIN after what is queued. */
static void finish_writing(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (c->flags & F_FIN)
        return;
    c->flags = (c->flags | F_FIN) & ~(uint32_t)F_MORE;
    if (c->state == NET_TCP_ESTABLISHED)
        c->state = NET_TCP_FIN_WAIT_1;
    else if (c->state == NET_TCP_CLOSE_WAIT)
        c->state = NET_TCP_LAST_ACK;
    if (c->tkind == T_PERSIST && c->wnd)
        c->tkind = T_NONE;      /* what waited for more to say goes now */
    tcp_output(s, c, now);
    tcp_wake(c);                /* a writer that waits can't write any more; perhaps both sides are done */
}

int net_tcp_shutdown(struct net_stack *s, struct net_tcp *c, int how, uint64_t now)
{
    if (!how || (how & ~(NET_TCP_SHUT_RD | NET_TCP_SHUT_WR)))
        return NET_EINVAL;
    net_lock(s);
    int e = c->state == NET_TCP_LISTEN || c->state == NET_TCP_CLOSED ? NET_ENOTCONN : NET_OK;
    if (!e && (how & NET_TCP_SHUT_RD) && !(c->flags & F_RD_SHUT)) {
        c->flags |= F_RD_SHUT;
        free_rx(s, c);
        if (c->state >= NET_TCP_ESTABLISHED && !(c->flags & F_EOF))
            tcp_send_ack(s, c, now);    /* a peer that waits for room has it now */
        tcp_wake(c);
    }
    if (!e && (how & NET_TCP_SHUT_WR))
        finish_writing(s, c, now);
    leave(s, now);
    return e;
}

static void close_listener(struct net_stack *s, struct net_tcp *l, uint64_t now)
{
    for (struct tcp_mini *m = s->tcp.syn_head, *n; m; m = n) {
        n = m->next;
        if (m->listener == l)
            tcp_mini_free(s, m);
    }
    while (l->x.l.head) {
        struct net_tcp *c = l->x.l.head;
        if (c->state != NET_TCP_TIME_WAIT)
            tcp_send_rst(s, c, now);
        tcp_free(s, c);
    }
}

/* No program holds it from here on. */
static void orphan(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    c->flags = (c->flags | F_ORPHAN) & ~(uint32_t)F_KEEP;
    s->tcp.owner[c->ep.owner].closed++;
    c->stall = c->closed_at = (uint32_t)now;    /* its patience begins here */
    if (c->state != NET_TCP_TIME_WAIT) {
        c->t_misc = now + NET_TCP_ORPHAN_LIFE_MS - 60000;
        tcp_due(s, c->t_misc);
    }
}

void net_tcp_close(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    if (!c)
        return;
    net_lock(s);
    c->ready = NULL;
    c->flags &= ~(uint32_t)(F_TX_HELD | F_RX_HELD);
    if (c->state == NET_TCP_LISTEN)
        close_listener(s, c, now);
    if (c->state <= NET_TCP_SYN_SENT) {
        tcp_free(s, c);
    } else if ((c->rx_len || c->ooo) && c->state != NET_TCP_TIME_WAIT) {
        tcp_send_rst(s, c, now);        /* RFC 9293 SHLD-3 */
        tcp_free(s, c);
    } else {
        orphan(s, c, now);
        free_rx(s, c);
        finish_writing(s, c, now);
        if (c->state == NET_TCP_TIME_WAIT || c->state == NET_TCP_FIN_WAIT_2)
            tcp_wind_down(s, c, now);
    }
    leave(s, now);
}

void net_tcp_abort(struct net_stack *s, struct net_tcp *c, uint64_t now)
{
    net_lock(s);
    if (c->state == NET_TCP_LISTEN) {
        close_listener(s, c, now);
        unlisten(s, c);
        c->state = NET_TCP_CLOSED;
        tcp_wake(c);
    } else if (c->state != NET_TCP_CLOSED) {
        /* RFC 9293 3.10.5: no RST before the peer knows of us, or after both
         * sides are done. */
        if (c->state == NET_TCP_SYN_RCVD || (c->state >= NET_TCP_ESTABLISHED && c->state <= NET_TCP_CLOSE_WAIT)
            || (c->flags & F_FIN && !(c->flags & F_FIN_SENT)))
            tcp_send_rst(s, c, now);
        tcp_done(s, c, NET_ECONNRESET);
    }
    leave(s, now);
}

unsigned net_tcp_events(struct net_stack *s, struct net_tcp *c)
{
    net_lock(s);
    unsigned e = 0;
    /* Also before it was ever connected: then every call fails at once. */
    int over = c->state == NET_TCP_CLOSED || c->state == NET_TCP_TIME_WAIT;
    if (c->error)
        e |= NET_TCP_ERR | NET_TCP_IN | NET_TCP_OUT;
    if (c->state == NET_TCP_LISTEN) {
        e |= c->x.l.n ? NET_TCP_IN : 0;
    } else {
        if (over || (c->flags & (F_EOF | F_RD_SHUT)) || c->rx_len)
            e |= NET_TCP_IN;
        if (over || (c->flags & F_FIN)
            || ((c->state == NET_TCP_ESTABLISHED || c->state == NET_TCP_CLOSE_WAIT) && tcp_writable(s, c)))
            e |= NET_TCP_OUT;   /* or it would say at once that it can't any more */
        else
            c->flags |= F_OUT_WAIT;
        if (over || ((c->flags & F_EOF) && (c->flags & F_FIN)))
            e |= NET_TCP_HUP;
    }
    net_unlock(s);
    return e;
}

int net_tcp_error(struct net_stack *s, struct net_tcp *c)
{
    net_lock(s);
    int e = c->error;
    c->error = 0;
    net_unlock(s);
    return e;
}

int net_tcp_set(struct net_stack *s, struct net_tcp *c, int opt, uint32_t v, uint64_t now)
{
    net_lock(s);
    int e = NET_OK;
    uint32_t bit = opt == NET_TCP_NODELAY ? F_NODELAY : opt == NET_TCP_KEEPALIVE ? F_KEEP : opt == NET_TCP_ECN ? F_WANT_ECN : 0;
    int live = c->state >= NET_TCP_ESTABLISHED;
    if (bit) {
        c->flags = v ? c->flags | bit : c->flags & ~bit;
        if (bit == F_NODELAY && live)
            tcp_output(s, c, now);
    } else if (opt == NET_TCP_KEEPIDLE && v >= 1 && v <= 1000000) {
        c->keepidle_s = v;
    } else if (opt == NET_TCP_KEEPINTVL && v >= 1 && v <= 1000000) {
        c->keepintvl_s = v;
    } else if (opt == NET_TCP_KEEPCNT && v >= 1 && v <= 255) {
        c->keepcnt = (uint8_t)v;
    } else if (opt == NET_TCP_USER_TIMEOUT && v <= 0x7fffffff) {
        c->user_ms = v;
    } else if (opt == NET_TCP_SNDBUF || opt == NET_TCP_RCVBUF) {
        v = v < NET_TCP_BUF_MIN ? NET_TCP_BUF_MIN : v > NET_TCP_BUF_MAX ? NET_TCP_BUF_MAX : v;
        *(opt == NET_TCP_SNDBUF ? &c->sndbuf : &c->rcvbuf) = v;
        if (live) {             /* more room is news, here or at the peer */
            tcp_out_event(s, c);
            tell_window(s, c, now);
        }
    } else if (opt == NET_TCP_TTL && v >= 1 && v <= 255) {
        c->ep.ttl = (uint8_t)v;
    } else if (opt == NET_TCP_IFINDEX) {
        if (c->state != NET_TCP_CLOSED || c->ep.lport)
            e = NET_EINVAL;     /* before the port is taken, which depends on it */
        else if (v > NET_MAX_IF || (v && !net_ifc(s, (int)v)))
            e = NET_ENODEV;
        else
            c->ep.ifindex = (uint8_t)v;
    } else {
        e = NET_EINVAL;
    }
    if ((opt == NET_TCP_KEEPALIVE || opt == NET_TCP_KEEPIDLE) && live && c->state != NET_TCP_TIME_WAIT) {
        c->t_misc = c->flags & F_KEEP ? now : NET_NEVER;        /* the timer works out the rest */
        tcp_due(s, c->t_misc);
    }
    leave(s, now);
    return e;
}

int net_tcp_get(struct net_stack *s, struct net_tcp *c, int opt, uint32_t *v)
{
    net_lock(s);
    int e = NET_OK;
    switch (opt) {
    case NET_TCP_NODELAY: *v = !!(c->flags & F_NODELAY); break;
    case NET_TCP_KEEPALIVE: *v = !!(c->flags & F_KEEP); break;
    case NET_TCP_ECN: *v = !!(c->flags & F_WANT_ECN); break;
    case NET_TCP_KEEPIDLE: *v = c->keepidle_s; break;
    case NET_TCP_KEEPINTVL: *v = c->keepintvl_s; break;
    case NET_TCP_KEEPCNT: *v = c->keepcnt; break;
    case NET_TCP_USER_TIMEOUT: *v = c->user_ms; break;
    case NET_TCP_SNDBUF: *v = c->sndbuf; break;
    case NET_TCP_RCVBUF: *v = c->rcvbuf; break;
    case NET_TCP_TTL: *v = c->ep.ttl; break;
    case NET_TCP_IFINDEX: *v = c->ep.ifindex; break;
    default: e = NET_EINVAL;
    }
    net_unlock(s);
    return e;
}

void net_tcp_info(struct net_stack *s, struct net_tcp *c, struct net_tcp_info *o)
{
    memset(o, 0, sizeof(*o));
    net_lock(s);
    o->laddr = net_addr4(c->ep.laddr);
    o->raddr = net_addr4(c->ep.raddr);
    o->lport = c->ep.lport;
    o->rport = c->ep.rport;
    o->state = c->state;
    o->ifindex = c->ep.ifindex;
    o->error = c->error;
    o->mem = (uint32_t)pb_raw_cost(&s->pool, sizeof(*c)) + c->used[RX] + c->used[TX];
    if (c->state == NET_TCP_LISTEN) {
        o->accept_waiting = c->x.l.n;
    } else {
        o->retries = c->retries;
        o->soft_error = c->soft_error;
        o->mss = c->mss;
        o->cwnd = c->x.cc.cwnd;
        o->ssthresh = c->x.cc.ssthresh;
        o->srtt_us = c->srtt;
        o->rto_ms = (uint32_t)tcp_rto_ms(c);
        o->snd_wnd = c->wnd;
        o->rcv_wnd = c->rcv_adv - c->rcv_nxt;
        o->unacked = c->nxt - c->una;
        o->unsent = c->tx_len > o->unacked ? c->tx_len - o->unacked : 0;
        o->unread = c->rx_len;
        o->sack = !!(c->opts & C_SACK);
        o->timestamps = !!(c->opts & C_TS);
        o->ecn = !!(c->opts & C_ECN);
        o->recovering = c->ca != CA_OPEN;
    }
    net_unlock(s);
}

void net_tcp_stats_get(struct net_stack *s, struct net_tcp_stats *out)
{
    net_lock(s);
    *out = s->tcp.st;
    net_unlock(s);
}

void net_tcp_usage_get(struct net_stack *s, struct net_tcp_usage *o)
{
    const struct tcp_stack *t = &s->tcp;
    net_lock(s);
    *o = (struct net_tcp_usage){ .conns = t->conns, .conn_max = t->conn_max, .syns = t->syns, .syn_max = t->syn_max,
                                 .time_waits = t->tws, .time_wait_max = t->tw_max, .bytes = t->used, .max = t->max,
                                 .shared = t->shared, .shared_max = t->shared_max };
    net_unlock(s);
}

void net_tcp_drop_closed(struct net_stack *s, uint64_t now)
{
    net_lock(s);
    while (end_orphan(s, -1, 0, now))
        ;
    while (end_time_wait(s, -1))
        ;
    leave(s, now);
}
