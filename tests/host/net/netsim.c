/* See netsim.h. Our own code. */
#include "netsim.h"

struct sim_ev {
    uint64_t at_us, order;
    int node, ifindex;
    uint32_t len;
    uint8_t *frame;
};

static int sooner(const struct sim_ev *a, const struct sim_ev *b)
{
    return a->at_us < b->at_us || (a->at_us == b->at_us && a->order < b->order);
}
static void push(struct sim *m, struct sim_ev e)
{
    if (m->nev == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 256;
        m->heap = realloc(m->heap, m->cap * sizeof(*m->heap));
        if (!m->heap)
            abort();
    }
    size_t i = m->nev++;
    for (; i && sooner(&e, &m->heap[(i - 1) / 2]); i = (i - 1) / 2)
        m->heap[i] = m->heap[(i - 1) / 2];
    m->heap[i] = e;
}
static struct sim_ev pop(struct sim *m)
{
    struct sim_ev top = m->heap[0], last = m->heap[--m->nev];
    size_t i = 0;
    for (;;) {
        size_t c = 2 * i + 1;
        if (c >= m->nev)
            break;
        if (c + 1 < m->nev && sooner(&m->heap[c + 1], &m->heap[c]))
            c++;
        if (!sooner(&m->heap[c], &last))
            break;
        m->heap[i] = m->heap[c];
        i = c;
    }
    if (m->nev)
        m->heap[i] = last;
    return top;
}

static int chance(struct sim *m, unsigned permille)
{
    return t_next(&m->rng) % 1000 < permille;
}
static void le32(FILE *f, uint32_t v)
{
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    fwrite(b, 1, 4, f);
}

#ifdef C2O_NET_TCP
static uint64_t sim_usec(void *ctx) { return *((struct tenv *)ctx)->us + ((struct tenv *)ctx)->us_off; }
#endif

/* The router's "fragmentation needed" (RFC 1191 4), from the far end's address. */
static void too_big(struct sim *m, struct sim_port *from, const uint8_t *f, unsigned mtu)
{
    uint8_t q[8 + 28];
    struct sim_ev e = { .at_us = m->now * 1000 + 1000, .node = from->node, .ifindex = from->ifindex, .len = 14 + 20 + 36,
                        .order = m->order++ };
    memcpy(q, f + 14, 28);
    e.frame = calloc(1, 128);
    if (!e.frame)
        abort();
    uint8_t msg[8 + 28];
    size_t n = b_icmp(msg, 3, 4, mtu, q, 28);
    b_eth(e.frame, f + 6, f, 0x0800);
    b_ip(e.frame + 14, r32(f + 30), r32(f + 26), 1, msg, n, 1, 0);
    push(m, e);
}

static int sim_xmit(void *ctx, struct pbuf *b)
{
    struct sim_port *from = ctx;
    struct sim *m = from->sim;
    struct sim_link *l = &m->link[from->link];
    uint64_t now_us = m->now * 1000, start = from->busy_until_us > now_us ? from->busy_until_us : now_us;
    uint64_t wire_us = l->bits_per_s ? (uint64_t)b->len * 8 * 1000000 / l->bits_per_s : 0;
    /* What waits for the wire, in frames of full size, whatever this one's
     * size is: a small one behind large ones is no reason to drop it. */
    uint64_t unit_us = l->bits_per_s ? 1514ull * 8 * 1000000 / l->bits_per_s : 0;
    uint64_t waiting = unit_us ? (start - now_us) / unit_us : 0;
    unsigned limit = l->queue ? l->queue : 1000;
    m->sent++;
    if (l->mtu && b->len > l->mtu + 14) {
        m->too_big++;
        pb_free(b);
        return 0;
    }
    if (l->ptb && b->len > l->ptb + 14 && (b->data[20] & 0x40)) {
        m->too_big++;
        too_big(m, from, b->data, l->ptb);
        pb_free(b);
        return 0;
    }
    if (m->filter && m->filter(m->filter_ctx, from->node, b->data, b->len)) {
        m->lost++;
        pb_free(b);
        return 0;
    }
    if (l->mark && waiting >= l->mark && b->data[12] == 8 && b->data[13] == 0
        && (b->data[15] & 3)) {
        b->data[15] |= 3;
        b_ip_fix(b->data + 14);
    }
    if (waiting >= limit) {
        m->queue_drop++;
        pb_free(b);
        return 0;
    }
    from->busy_until_us = start + wire_us;
    if (m->pcap) {
        le32(m->pcap, (uint32_t)(now_us / 1000000));
        le32(m->pcap, (uint32_t)(now_us % 1000000));
        le32(m->pcap, b->len);
        le32(m->pcap, b->len);
        fwrite(b->data, 1, b->len, m->pcap);
    }
    for (int n = 0; n < m->nnodes; n++)
        for (int p = 0; p < m->node[n].nports; p++) {
            struct sim_port *to = &m->node[n].port[p];
            if (to == from || to->link != from->link)
                continue;
            if (chance(m, l->loss)) {
                m->lost++;
                continue;
            }
            int copies = 1;
            if (chance(m, l->dup)) {
                copies = 2;
                m->duplicated++;
            }
            while (copies--) {
                struct sim_ev e = { .node = n, .ifindex = to->ifindex, .len = b->len, .order = m->order++ };
                e.frame = malloc(b->len);
                if (!e.frame)
                    abort();
                memcpy(e.frame, b->data, b->len);
                uint64_t d = (uint64_t)l->delay_ms * 1000;
                if (l->jitter_ms)
                    d += t_next(&m->rng) % ((uint64_t)l->jitter_ms * 1000);
                if (chance(m, l->reorder)) {
                    d += (uint64_t)(l->reorder_ms ? l->reorder_ms : 20) * 1000;
                    m->reordered++;
                }
                if (b->len > 34 && e.frame[12] == 8 && e.frame[13] == 0 && !(r16(e.frame + 20) & 0x3fff)
                    && chance(m, l->corrupt)) {
                    uint32_t total = r16(e.frame + 16);
                    uint64_t bit = t_next(&m->rng) % (total * 8);
                    e.frame[14 + bit / 8] ^= (uint8_t)(1 << bit % 8);
                    m->corrupted++;
                }
                e.at_us = start + wire_us + d;
                push(m, e);
            }
        }
    pb_free(b);
    return 0;
}

void sim_init(struct sim *m, uint64_t seed)
{
    memset(m, 0, sizeof(*m));
    m->rng = seed;
    m->now = 1000;
    m->us = m->now * 1000;
}

int sim_node(struct sim *m) { return sim_node_with(m, NULL); }

int sim_node_with(struct sim *m, const struct net_config *cfg)
{
    int n = m->nnodes++;
    struct sim_node *nd = &m->node[n];
    tenv_init(&nd->e);
    nd->e.rng = m->rng + 1000 + (uint64_t)n;
    nd->e.us = &m->us;
    nd->e.env.size = rig_size;
#ifdef C2O_NET_TCP
    nd->e.env.usec = sim_usec;
#endif
    nd->s = net_new(&nd->e.env, cfg);
    if (!nd->s)
        abort();
    return n;
}

int sim_attach(struct sim *m, int node, int link, uint32_t addr, unsigned prefix, unsigned mtu)
{
    struct sim_node *nd = &m->node[node];
    struct sim_port *p = &nd->port[nd->nports];
    *p = (struct sim_port){ .sim = m, .node = node, .link = link };
    struct net_ifconf c = { .mac = { 2, 0, 0, 0, (uint8_t)node, (uint8_t)(nd->nports + 2) },
                            .mtu = (uint16_t)mtu, .ctx = p, .xmit = sim_xmit };
    p->ifindex = net_if_add(nd->s, &c);
    nd->nports++;
    CHECK(p->ifindex >= 2);
    CHECK(net_if_set_up(nd->s, p->ifindex, 1, m->now) == NET_OK);
    CHECK(net_addr_add(nd->s, p->ifindex, addr, prefix, m->now) == NET_OK);
    return p->ifindex;
}

int sim_pcap(struct sim *m, const char *path)
{
    m->pcap = fopen(path, "wb");
    if (!m->pcap)
        return -1;
    le32(m->pcap, 0xa1b2c3d4);
    le32(m->pcap, 2 | 4u << 16);
    le32(m->pcap, 0);
    le32(m->pcap, 0);
    le32(m->pcap, 0x40000);
    le32(m->pcap, 1);       /* Ethernet */
    return 0;
}

void sim_run(struct sim *m, uint64_t ms)
{
    uint64_t end = m->now + ms;
    for (;;) {
        uint64_t next = end + 1;
        for (int n = 0; n < m->nnodes; n++) {
            uint64_t t = net_tick(m->node[n].s, m->now);
            if (t <= m->now)
                t = m->now + 1;
            if (t < next)
                next = t;
        }
        /* Frames due up to the next timer, one at a time: handling one may
         * send another that is due sooner than the rest. */
        if (m->nev && (m->heap[0].at_us + 999) / 1000 <= (next < end ? next : end)) {
            struct sim_ev e = pop(m);
            uint64_t at = (e.at_us + 999) / 1000;
            if (at > m->now)
                m->now = at;
            if (e.at_us > m->us)
                m->us = e.at_us;
            struct net_stack *s = m->node[e.node].s;
            struct pbuf *b = pb_alloc(net_pool(s), 0, e.len, 0);
            if (b) {
                memcpy(b->data, e.frame, e.len);
                m->delivered++;
                net_input(s, e.ifindex, b, m->now);
            }
            free(e.frame);
            continue;
        }
        if (next > end)
            break;
        m->now = next;
        m->us = next * 1000;
    }
    m->now = end;
    m->us = end * 1000;
}

void sim_free(struct sim *m)
{
    for (size_t i = 0; i < m->nev; i++)
        free(m->heap[i].frame);
    free(m->heap);
    for (int n = 0; n < m->nnodes; n++) {
        net_free(m->node[n].s);
        CHECK(m->node[n].e.blocks == 0 && m->node[n].e.bytes == 0);
    }
    if (m->pcap)
        fclose(m->pcap);
}

int sim_failed(void) { return check_failures; }
