/* Reassembly (RFC 791 3.2) with hard bounds: NET_REASS_MAX datagrams, a few
 * per source, NET_REASS_BYTES of buffers, NET_REASS_FRAGS fragments, and a
 * time limit that later fragments do not extend. Any overlap ends the whole
 * datagram, also what is still to come (RFC 5722, RFC 8200 4.5, applied to
 * IPv4 too); an exact copy of a fragment is passed over. Our own code. */
#include "internal.h"

static uint32_t off_of(const struct pbuf *b) { return (uint32_t)(get16(b->data + 6) & IP_OFFMASK) * 8; }
static uint32_t len_of(const struct pbuf *b) { return b->len - (uint32_t)(b->data[0] & 15) * 4; }
static const uint8_t *payload(const struct pbuf *b) { return b->data + (b->data[0] & 15) * 4; }

static void empty(struct net_stack *s, struct reass *c)
{
    while (c->list) {
        struct pbuf *b = c->list;
        c->list = b->next;
        pb_free(b);
    }
    s->reass_bytes -= c->bytes;
    c->bytes = c->nfrags = c->have = 0;
}

static void done(struct net_stack *s, struct reass *c)
{
    empty(s, c);
    memset(c, 0, sizeof(*c));
}

/* Nothing of this datagram is taken any more; the place stays until its
 * time is up (or somebody needs it). */
static void kill(struct net_stack *s, struct reass *c)
{
    empty(s, c);
    c->dead = 1;
}

/* Which of two goes first: a dead one before a living one, then the older. */
static int goes_before(const struct reass *a, const struct reass *b)
{
    return !b || a->dead > b->dead || (a->dead == b->dead && a->born < b->born);
}

/* The context for the datagram, made if need be. A source that has its
 * share gives up its own oldest: the late copy of a fragment of a datagram
 * already done would otherwise hold a place for NET_REASS_MS and, four of
 * them, shut the source out. */
static struct reass *context(struct net_stack *s, const struct ip4_info *in, uint16_t id, uint64_t now)
{
    struct reass *spare = NULL, *oldest = NULL, *own = NULL;
    unsigned same = 0;
    for (int i = 0; i < NET_REASS_MAX; i++) {
        struct reass *c = &s->reass[i];
        if (!c->used) {
            spare = c;
            continue;
        }
        if (c->src == in->src && c->dst == in->dst && c->id == id && c->proto == in->proto
            && c->ifindex == in->ifindex)
            return c;
        if (c->src == in->src) {
            same++;
            if (goes_before(c, own))
                own = c;
        }
        if (goes_before(c, oldest))
            oldest = c;
    }
    if (same >= NET_REASS_PER_SRC)
        spare = NULL, oldest = own;
    if (!spare) {
        if (!oldest->dead)
            s->st.reass_limit++;
        done(s, oldest);
        spare = oldest;
    }
    spare->used = 1;
    spare->src = in->src;
    spare->dst = in->dst;
    spare->id = id;
    spare->proto = in->proto;
    spare->ifindex = in->ifindex;
    spare->l2bcast = in->l2bcast;
    spare->deadline = now + NET_REASS_MS;
    spare->born = s->reass_born++;
    return spare;
}

/* Room for n more bytes, giving up the oldest other datagrams. */
static int make_room(struct net_stack *s, const struct reass *keep, uint32_t n)
{
    while (n > NET_REASS_BYTES - s->reass_bytes) {
        struct reass *oldest = NULL;
        for (int i = 0; i < NET_REASS_MAX; i++) {
            struct reass *c = &s->reass[i];
            if (c != keep && c->used && c->bytes && (!oldest || c->born < oldest->born))
                oldest = c;
        }
        if (!oldest)
            return 0;
        s->st.reass_limit++;
        done(s, oldest);
    }
    return 1;
}

/* The whole datagram as one packet, with the first fragment's header. */
static struct pbuf *assemble(struct net_stack *s, struct reass *c)
{
    uint32_t hlen = (uint32_t)(c->list->data[0] & 15) * 4;
    if (off_of(c->list) || hlen + c->total > 65535) {
        s->st.reass_bad++;
        kill(s, c);
        return NULL;
    }
    struct pbuf *whole = pb_alloc(&s->pool, NET_HEADROOM, hlen + c->total, 0);
    if (!whole) {
        s->st.no_memory++;
        done(s, c);
        return NULL;
    }
    memcpy(whole->data, c->list->data, hlen);
    for (struct pbuf *b = c->list; b; b = b->next)
        memcpy(whole->data + hlen + off_of(b), payload(b), len_of(b));
    put16(whole->data + 2, (uint16_t)(hlen + c->total));
    put16(whole->data + 6, 0);
    put16(whole->data + 10, 0);
    put16(whole->data + 10, ck_of(whole->data, hlen));
    s->st.reass_done++;
    done(s, c);
    return whole;
}

struct pbuf *reass_input(struct net_stack *s, struct pbuf *b, const struct ip4_info *in, uint64_t now)
{
    uint16_t frag = get16(b->data + 6);
    uint32_t off = off_of(b), len = len_of(b), end = off + len;
    int more = !!(frag & IP_MF);
    s->st.frag_rx++;
    if (!len || (more && len % 8) || end > 65535 - IP_HLEN) {
        s->st.reass_bad++;
        goto drop;
    }
    struct reass *c = context(s, in, get16(b->data + 4), now);
    if (c->dead)
        goto drop;
    /* Where it belongs, and what it touches. */
    struct pbuf **at = &c->list;
    while (*at && off_of(*at) < off)
        at = &(*at)->next;
    struct pbuf *next = *at, *prev = NULL;
    for (struct pbuf *p = c->list; p != next; p = p->next)
        prev = p;
    if (next && off_of(next) == off && len_of(next) == len && !!(get16(next->data + 6) & IP_MF) == more
        && !memcmp(payload(next), payload(b), len))
        goto drop;
    if ((prev && off_of(prev) + len_of(prev) > off) || (next && end > off_of(next))) {
        s->st.reass_overlap++;
        kill(s, c);
        goto drop;
    }
    /* One end, and nothing beyond it. */
    int wrong;
    if (!more)
        wrong = c->total ? c->total != end : next != NULL;
    else
        wrong = c->total && end >= c->total;
    if (wrong) {
        s->st.reass_bad++;
        kill(s, c);
        goto drop;
    }
    if (c->nfrags >= NET_REASS_FRAGS) {
        s->st.reass_limit++;
        kill(s, c);
        goto drop;
    }
    uint32_t charge = (uint32_t)pb_charge(b);
    if (charge > NET_REASS_BYTES || !make_room(s, c, charge)) {
        s->st.reass_limit++;
        kill(s, c);
        goto drop;
    }
    b->next = next;
    *at = b;
    c->nfrags++;
    c->bytes += charge;
    s->reass_bytes += charge;
    c->have += len;
    if (!more)
        c->total = end;
    /* No two overlap and none passes the end: the right sum is all of it. */
    if (c->total && c->have == c->total)
        return assemble(s, c);
    return NULL;
drop:
    pb_free(b);
    return NULL;
}

void reass_tick(struct net_stack *s, uint64_t now)
{
    for (int i = 0; i < NET_REASS_MAX; i++) {
        struct reass *c = &s->reass[i];
        if (!c->used || now < c->deadline)
            continue;
        if (!c->dead) {
            s->st.reass_timeout++;
            if (c->list) {      /* RFC 792: only with fragment 0, which icmp.c sees to */
                struct ip4_info in = { .src = c->src, .dst = c->dst, .proto = c->proto, .ifindex = c->ifindex,
                                       .hlen = (uint32_t)(c->list->data[0] & 15) * 4, .l2bcast = c->l2bcast };
                const struct netif *n = net_ifc(s, c->ifindex);
                in.bcast = c->dst == IP_BCAST || ip_is_multicast(c->dst) || (n && net_is_dbcast(n, c->dst));
                /* The quote shows the fragment as it came; its offset is 0. */
                icmp_send_error(s, c->list, &in, 11, 1, now);
            }
        }
        done(s, c);
    }
}

uint64_t reass_deadline(struct net_stack *s)
{
    uint64_t next = NET_NEVER;
    for (int i = 0; i < NET_REASS_MAX; i++)
        if (s->reass[i].used && s->reass[i].deadline < next)
            next = s->reass[i].deadline;
    return next;
}

void reass_flush(struct net_stack *s, int ifindex)
{
    for (int i = 0; i < NET_REASS_MAX; i++)
        if (s->reass[i].used && s->reass[i].ifindex == ifindex)
            done(s, &s->reass[i]);
}
