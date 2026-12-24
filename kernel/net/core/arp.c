/* ARP (RFC 826) and its cache.
 *
 * States: INCOMPLETE (asked everybody, datagrams wait), REACHABLE (heard
 * from within NET_ARP_REACH_MS), STALE (usable, but asked again on the next
 * use), PROBE (asking that host alone while still sending to it; RFC 1122
 * 2.3.2.1's unicast poll).
 *
 * Against a hostile wire:
 * - No packet makes an entry: only our own need to send does. What a request
 *   says about its sender is answered and forgotten.
 * - An entry made by a reply to somebody we did not address (an echo reply,
 *   an ICMP error) is a stranger's: at most NET_ARP_STRANGERS of them, they
 *   go first, they never push out one of ours, and their waiting datagrams
 *   have a small room of their own.
 * - A claim of another hardware address does not change the entry. The one
 *   held is asked alone and everybody by broadcast, NET_ARP_TRIES rounds,
 *   NET_ARP_RETRY_MS apart; a round counts only if both questions were
 *   sent. Any ARP from the held address, or any frame for us from it, ends
 *   the matter: kept, counted as a conflict. Only when it stayed silent
 *   through every round: another address that answered is taken; two
 *   others: the entry is forgotten; none: kept. At most one such attempt
 *   every other second, and the entry does not expire while it runs.
 * A host on the same link can still win the race for the first answer, or
 * silence the true owner; ARP has no way to tell them apart. Our own code. */
#include "internal.h"

#define ARP_LEN 28

static struct arp_entry *find(struct net_stack *s, int ifindex, uint32_t ip)
{
    for (int i = 0; i < NET_ARP_ENTRIES; i++)
        if (s->arp[i].state != NET_ARP_NONE && s->arp[i].ifindex == ifindex && s->arp[i].ip == ip)
            return &s->arp[i];
    return NULL;
}

/* Frees the waiting datagram *at of e. */
static void unqueue(struct net_stack *s, struct arp_entry *e, struct pbuf **at)
{
    struct pbuf *b = *at;
    *at = b->next;
    uint32_t n = (uint32_t)pb_charge(b);
    e->npend--;
    e->pend_bytes -= n;
    s->arp_pend_bytes -= n;
    if (b->stranger)
        s->arp_pend_strangers -= n;
    pb_free(b);
}

/* The oldest waiting reply to a stranger in e, or NULL. */
static struct pbuf **strangers_in(struct arp_entry *e)
{
    for (struct pbuf **at = &e->pend; *at; at = &(*at)->next)
        if ((*at)->stranger)
            return at;
    return NULL;
}

static void release(struct net_stack *s, struct arp_entry *e)
{
    while (e->pend)
        unqueue(s, e, &e->pend);
    memset(e, 0, sizeof(*e));
}

/* A request (to mac) or a reply; 0 if it could not be sent. */
static int arp_emit(struct net_stack *s, int ifindex, uint16_t op, const uint8_t *edst,
                     uint32_t spa, const uint8_t *tha, uint32_t tpa)
{
    struct netif *n = net_ifc(s, ifindex);
    struct pbuf *b = n ? net_txbuf(s, ARP_LEN, 0) : NULL;
    if (!b)
        return 0;
    uint8_t *a = b->data;
    put16(a, 1);                /* Ethernet */
    put16(a + 2, ETH_IPV4);
    a[4] = 6;
    a[5] = 4;
    put16(a + 6, op);
    memcpy(a + 8, n->mac, 6);
    put32(a + 14, spa);
    if (tha)
        memcpy(a + 18, tha, 6);
    put32(a + 24, tpa);
    return !eth_send(s, ifindex, edst, ETH_ARP, b);
}

static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

void arp_announce(struct net_stack *s, int ifindex, uint32_t addr)
{
    arp_emit(s, ifindex, 1, broadcast, addr, NULL, addr);       /* RFC 5227 3 */
}

/* Our address to ask from: the one in the target's subnet. */
static uint32_t asker(struct netif *n, uint32_t ip)
{
    uint32_t any = 0;
    for (int i = 0; i < NET_MAX_ADDR; i++) {
        if (!n->addr[i].used)
            continue;
        if (!((n->addr[i].addr ^ ip) & ip_mask(n->addr[i].prefix)))
            return n->addr[i].addr;
        if (!any)
            any = n->addr[i].addr;
    }
    return any;
}

static int ask(struct net_stack *s, struct arp_entry *e)
{
    struct netif *n = net_ifc(s, e->ifindex);
    return n && arp_emit(s, e->ifindex, 1, e->state == NET_ARP_PROBE ? e->mac : broadcast,
                 asker(n, e->ip), NULL, e->ip);
}

/* Which entry goes first when the table is full: a stranger's before ours,
 * a question never answered before anything that was, and among those a
 * confirmed or disputed one last. */
static int rank(const struct arp_entry *e)
{
    if (e->poll_until)
        return 3;
    switch (e->state) {
    case NET_ARP_INCOMPLETE: return 0;
    case NET_ARP_STALE: return 1;
    case NET_ARP_PROBE: return 2;
    default: return 3;
    }
}

static int goes_first(const struct arp_entry *a, const struct arp_entry *b)
{
    if (a->stranger != b->stranger)
        return a->stranger;
    if (rank(a) != rank(b))
        return rank(a) < rank(b);
    return a->used_at < b->used_at;
}

/* A place for a need of ours (stranger 0) or for a reply to a stranger (1),
 * which only takes an empty one or another stranger's. */
static struct arp_entry *make(struct net_stack *s, int stranger)
{
    struct arp_entry *empty = NULL, *victim = NULL;
    unsigned strangers = 0;
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        struct arp_entry *e = &s->arp[i];
        if (e->state == NET_ARP_NONE) {
            if (!empty)
                empty = e;
            continue;
        }
        strangers += e->stranger;
        if (stranger && !e->stranger)
            continue;
        if (!victim || goes_first(e, victim))
            victim = e;
    }
    if (empty && !(stranger && strangers >= NET_ARP_STRANGERS))
        return empty;
    if (victim)
        release(s, victim);
    return victim;
}

/* Tells whoever sent b that it did not go. */
static void tell(struct net_stack *s, const struct pbuf *b, int why, int ifindex)
{
    struct net_sock_err err = { .err = why };
    sock_fail(s, b->data, b->len, &err, 0, ifindex);
}

/* The wait is over: send what waited, to mac. */
static void resolved(struct net_stack *s, struct arp_entry *e, const uint8_t *mac, uint64_t now)
{
    memcpy(e->mac, mac, 6);
    e->state = NET_ARP_REACHABLE;
    e->expire = now + NET_ARP_REACH_MS;
    struct pbuf *b = e->pend;
    int ifindex = e->ifindex;
    s->arp_pend_bytes -= e->pend_bytes;
    e->pend = NULL;
    e->npend = e->pend_bytes = 0;
    while (b) {
        struct pbuf *next = b->next;
        b->next = NULL;
        if (b->stranger)
            s->arp_pend_strangers -= (uint32_t)pb_charge(b);
        /* Its send said all is well, and only now it is cut to fragments. */
        struct pbuf *all = ip4_cut(s, ifindex, b);
        if (!all)
            tell(s, b, NET_ENOMEM, ifindex);
        if (all != b)
            pb_free(b);
        eth_send_chain(s, ifindex, mac, ETH_IPV4, all);
        b = next;
    }
}

/* One round of an attempt: the address held alone, and everybody. */
static void poll_round(struct net_stack *s, struct arp_entry *e, uint64_t now)
{
    struct netif *n = net_ifc(s, e->ifindex);
    uint32_t from = n ? asker(n, e->ip) : 0;
    int one = arp_emit(s, e->ifindex, 1, e->mac, from, NULL, e->ip);
    int all = arp_emit(s, e->ifindex, 1, broadcast, from, NULL, e->ip);
    e->poll_sent = (uint8_t)(one && all);
    e->poll_asked++;
    e->poll_until = now + NET_ARP_RETRY_MS;
}

/* Somebody says e's address is elsewhere. */
static void poll_start(struct net_stack *s, struct arp_entry *e, uint64_t now)
{
    if (now < e->poll_next)
        return;
    e->poll_next = now + 2 * NET_ARP_RETRY_MS;
    e->poll_rounds = e->poll_asked = e->heard_new = e->heard_more = 0;
    poll_round(s, e, now);
}

static void poll_answer(struct arp_entry *e, const uint8_t *sha)
{
    if (!e->heard_new) {
        e->heard_new = 1;
        memcpy(e->poll_mac, sha, 6);
    } else if (memcmp(e->poll_mac, sha, 6)) {
        e->heard_more = 1;
    }
}

/* The address held spoke up: the claim is turned down. */
static void poll_refused(struct net_stack *s, struct arp_entry *e, uint64_t now)
{
    e->poll_until = 0;
    s->st.arp_conflict++;
    if (e->state == NET_ARP_PROBE) {    /* a fresh start for our own probe */
        e->tries = 1;
        e->expire = now + NET_ARP_RETRY_MS;
    }
}

/* A round is over. May free e. */
static void poll_step(struct net_stack *s, struct arp_entry *e, uint64_t now)
{
    e->poll_rounds = (uint8_t)(e->poll_rounds + e->poll_sent);
    if (e->poll_rounds < NET_ARP_TRIES && e->poll_asked < 2 * NET_ARP_TRIES) {
        poll_round(s, e, now);
        return;
    }
    e->poll_until = 0;
    if (e->poll_rounds < NET_ARP_TRIES)
        return;                 /* we could not ask: nothing is shown */
    if (e->heard_more) {
        release(s, e);
    } else if (e->heard_new) {
        memcpy(e->mac, e->poll_mac, 6);
        e->state = NET_ARP_REACHABLE;
        e->expire = now + NET_ARP_REACH_MS;
    }
}

/* A frame for us came from mac: whoever holds it is there. */
void arp_seen(struct net_stack *s, int ifindex, const uint8_t mac[6], uint64_t now)
{
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        struct arp_entry *e = &s->arp[i];
        if (e->state != NET_ARP_NONE && e->poll_until && e->ifindex == ifindex && !memcmp(e->mac, mac, 6))
            poll_refused(s, e, now);
    }
}

void arp_input(struct net_stack *s, int ifindex, struct pbuf *b, uint64_t now)
{
    struct netif *n = net_ifc(s, ifindex);
    const uint8_t *a = b->data;
    s->st.arp_rx++;
    if (b->len < ARP_LEN || get16(a) != 1 || get16(a + 2) != ETH_IPV4 || a[4] != 6 || a[5] != 4) {
        s->st.arp_bad++;
        return;
    }
    unsigned op = get16(a + 6);
    const uint8_t *sha = a + 8;
    uint32_t spa = get32(a + 14), tpa = get32(a + 24);
    static const uint8_t zero[6];
    if ((op != 1 && op != 2) || (sha[0] & 1) || !memcmp(sha, zero, 6)
        || (spa && (!ip_is_host(spa) || ip_is_loop(spa)))) {
        s->st.arp_bad++;
        return;
    }
    if (!memcmp(sha, n->mac, 6))
        return;                 /* our own, come back */
    int for_us = tpa && net_if_has(n, tpa);
    if (spa && net_is_local(s, spa)) {
        s->st.arp_conflict++;   /* someone else says our address is theirs */
    } else if (spa) {
        struct arp_entry *e = find(s, ifindex, spa);
        if (!e) {
            /* A packet makes no entry. */
        } else if (e->state == NET_ARP_INCOMPLETE) {
            if (for_us)
                resolved(s, e, sha, now);
        } else if (!memcmp(e->mac, sha, 6)) {
            if (e->poll_until)
                poll_refused(s, e, now);
            if (for_us) {       /* it is there */
                e->state = NET_ARP_REACHABLE;
                e->expire = now + NET_ARP_REACH_MS;
            }
        } else {
            s->st.arp_protected++;
            if (!e->poll_until)
                poll_start(s, e, now);
            else if (op == 2 && for_us && e->poll_sent && now < e->poll_until)
                poll_answer(e, sha);
        }
    }
    if (op == 1 && for_us)
        arp_emit(s, ifindex, 2, sha, tpa, sha, spa);
}

/* Adds the datagram, whole, to what waits for e. A reply to a stranger never takes
 * the place of one of ours; ours take theirs. */
static void enqueue(struct net_stack *s, struct arp_entry *e, struct pbuf *b, int stranger)
{
    uint32_t n = (uint32_t)pb_charge(b);
    b->stranger = (uint8_t)stranger;
    if (n > NET_ARP_PEND_BYTES)
        goto drop;              /* too big to wait: the others stay */
    while (e->pend && (e->npend >= NET_ARP_PEND || e->pend_bytes + n > NET_ARP_PEND_BYTES)) {
        struct pbuf **at = strangers_in(e);
        if (!at && stranger)
            goto drop;
        unqueue(s, e, at ? at : &e->pend);
        s->st.arp_pend_dropped++;
    }
    if (stranger && n > NET_ARP_PEND_STRANGERS - s->arp_pend_strangers)
        goto drop;
    for (int i = 0; !stranger && i < NET_ARP_ENTRIES; i++) {
        struct pbuf **at;
        while (n > s->arp_max - s->arp_pend_bytes && (at = strangers_in(&s->arp[i]))) {
            unqueue(s, &s->arp[i], at);
            s->st.arp_pend_dropped++;
        }
    }
    if (n > s->arp_max - s->arp_pend_bytes)
        goto drop;
    struct pbuf **at = &e->pend;
    while (*at)
        at = &(*at)->next;
    b->next = NULL;
    *at = b;
    e->npend++;
    e->pend_bytes += n;
    s->arp_pend_bytes += n;
    if (stranger)
        s->arp_pend_strangers += n;
    return;
drop:
    s->st.arp_pend_dropped++;
    pb_free(b);
}

int arp_output(struct net_stack *s, int ifindex, uint32_t nexthop, struct pbuf *b, int stranger, uint64_t now)
{
    struct arp_entry *e = find(s, ifindex, nexthop);
    if (e && e->poll_until && now >= e->poll_until) {
        poll_step(s, e, now);
        if (e->state == NET_ARP_NONE)
            e = NULL;
    }
    if (!e) {
        e = make(s, stranger);
        if (!e) {               /* all places are ours: the stranger goes without */
            s->st.arp_table_full++;
            pb_free(b);
            return NET_OK;
        }
        e->state = NET_ARP_INCOMPLETE;
        e->ifindex = (uint8_t)ifindex;
        e->ip = nexthop;
        e->stranger = (uint8_t)stranger;
        e->used_at = now;
        e->tries = 1;
        e->expire = now + NET_ARP_RETRY_MS;
        enqueue(s, e, b, stranger);
        ask(s, e);
        return NET_OK;
    }
    if (!stranger)
        e->stranger = 0;        /* we use it: ours from here on */
    if (!stranger || e->stranger)
        e->used_at = now;
    if (e->state == NET_ARP_INCOMPLETE) {
        enqueue(s, e, b, stranger);
        return NET_OK;
    }
    if (e->state == NET_ARP_REACHABLE && now >= e->expire)
        e->state = NET_ARP_STALE;
    if (e->state == NET_ARP_STALE) {
        e->state = NET_ARP_PROBE;
        e->expire = now + NET_ARP_RETRY_MS;
        e->tries = (uint8_t)ask(s, e);
    }
    struct pbuf *all = ip4_cut(s, ifindex, b);
    if (all != b)
        pb_free(b);
    eth_send_chain(s, ifindex, e->mac, ETH_IPV4, all);
    return all ? NET_OK : NET_ENOMEM;
}

/* Nobody answered: tell whoever sent what waited. */
static void failed(struct net_stack *s, struct arp_entry *e)
{
    for (struct pbuf *b = e->pend; b; b = b->next)
        tell(s, b, NET_EHOSTUNREACH, e->ifindex);
    s->st.arp_failed++;
    release(s, e);
}

void arp_tick(struct net_stack *s, uint64_t now)
{
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        struct arp_entry *e = &s->arp[i];
        if (e->state != NET_ARP_NONE && e->poll_until && now >= e->poll_until)
            poll_step(s, e, now);
        if (e->state == NET_ARP_NONE || e->poll_until || now < e->expire)
            continue;           /* a disputed entry does not expire meanwhile */
        switch (e->state) {
        case NET_ARP_REACHABLE:
            e->state = NET_ARP_STALE;
            e->expire = now + NET_ARP_STALE_MS;
            break;
        case NET_ARP_STALE:
            release(s, e);
            break;
        default:                /* INCOMPLETE, PROBE */
            if (e->tries < NET_ARP_TRIES) {
                e->expire = now + NET_ARP_RETRY_MS;
                /* A probe counts only what was sent: an address is not
                 * given up over questions never asked. What waits for a
                 * first answer does not wait for ever. */
                int sent = ask(s, e);
                e->tries = (uint8_t)(e->tries + (sent || e->state == NET_ARP_INCOMPLETE));
            } else if (e->state == NET_ARP_INCOMPLETE) {
                failed(s, e);
            } else {
                release(s, e);
            }
        }
    }
}

uint64_t arp_deadline(struct net_stack *s)
{
    uint64_t next = NET_NEVER;
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        const struct arp_entry *e = &s->arp[i];
        if (e->state == NET_ARP_NONE)
            continue;
        uint64_t at = e->poll_until ? e->poll_until : e->expire;
        if (at < next)
            next = at;
    }
    return next;
}

void arp_flush(struct net_stack *s, int ifindex)
{
    for (int i = 0; i < NET_ARP_ENTRIES; i++)
        if (s->arp[i].state != NET_ARP_NONE && s->arp[i].ifindex == ifindex)
            release(s, &s->arp[i]);
}

int net_arp_state(struct net_stack *s, int ifindex, uint32_t ip, uint8_t mac[6])
{
    net_lock(s);
    struct arp_entry *e = find(s, ifindex, ip);
    int state = e ? e->state : NET_ARP_NONE;
    if (e && mac)
        memcpy(mac, e->mac, 6);
    net_unlock(s);
    return state;
}
