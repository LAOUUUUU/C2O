/* Ethernet II transmission: 0, or -1 if the frame did not leave. Our own code. */
#include "internal.h"

struct pbuf *net_txbuf(struct net_stack *s, uint32_t len, int data)
{
    struct pbuf *b = pb_alloc_keep(&s->pool, NET_HEADROOM, len, ETH_MIN, data ? s->pool.limit / NET_POOL_KEEP : 0);
    if (!b)
        s->st.no_memory++;
    return b;
}

int eth_send(struct net_stack *s, int ifindex, const uint8_t dst[6], uint16_t type, struct pbuf *b)
{
    struct netif *n = net_ifc(s, ifindex);
    uint8_t *h = n && n->up ? pb_push(b, ETH_HLEN) : NULL;
    if (!h) {
        s->st.tx_failed++;
        pb_free(b);
        return -1;
    }
    memcpy(h, dst, 6);
    memcpy(h + 6, n->mac, 6);
    put16(h + 12, type);
    if (b->len < ETH_MIN) {
        uint32_t more = ETH_MIN - b->len;
        uint8_t *pad = pb_put(b, more);
        if (pad)
            memset(pad, 0, more);
    }
    s->st.tx_frames++;
    if (n->xmit(n->ctx, b)) {
        s->st.tx_failed++;
        return -1;
    }
    return 0;
}

void eth_send_chain(struct net_stack *s, int ifindex, const uint8_t dst[6], uint16_t type, struct pbuf *b)
{
    while (b) {
        struct pbuf *next = b->frag;
        b->frag = NULL;
        eth_send(s, ifindex, dst, type, b);
        b = next;
    }
}
