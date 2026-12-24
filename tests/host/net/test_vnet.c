/* The virtio network driver's pure part (virtio_net.h) against hand-made
 * configurations and a hostile device. Our own code. */
#include <stdlib.h>
#include "check.h"
#include "virtio_net.h"

static const uint8_t RND[6] = { 0xff, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const uint8_t CFG[12] = { 0x52, 0x54, 0, 0x12, 0x34, 0x56, 1, 0, 0, 0, 0xdc, 0x05 };
#define ALL (VNET_F_MAC | VNET_F_STATUS | VNET_F_MTU)

static void config(void)
{
    struct vnet_conf c;
    CHECK(vnet_features_want() == ((1ull << 3) | (1ull << 5) | (1ull << 16)));
    CHECK(!vnet_conf_parse(CFG, ALL, 1, RND, 256, &c));
    CHECK(!memcmp(c.mac, CFG, 6) && !c.mac_random && c.mtu == 1500 && c.hdr == 12);
    CHECK(c.room >= 1514 && c.slot == 2048 && c.slots == 128);
    CHECK(!vnet_conf_parse(CFG, ALL, 0, RND, 256, &c) && c.hdr == 10);
    /* no features: an address of our own, one card's and marked local */
    CHECK(!vnet_conf_parse(CFG, 0, 1, RND, 256, &c));
    CHECK(c.mac_random && c.mac[0] == 0xfe && !memcmp(c.mac + 1, RND + 1, 5) && c.mtu == 1500);
    static const uint8_t zero[12], group[12] = { 1, 2, 3, 4, 5, 6 };
    CHECK(!vnet_conf_parse(zero, VNET_F_MAC, 1, RND, 256, &c) && c.mac_random);
    CHECK(!vnet_conf_parse(group, VNET_F_MAC, 1, RND, 256, &c) && c.mac_random && !(c.mac[0] & 1));
    /* the MTU, and what it does to the memory */
    for (unsigned m = 0; m < 65536; m++) {
        uint8_t g[12];
        memcpy(g, CFG, 12);
        g[10] = (uint8_t)m;
        g[11] = (uint8_t)(m >> 8);
        int r = vnet_conf_parse(g, ALL, 1, RND, 256, &c);
        CHECK(r == (m < 68 ? -1 : 0));
        if (r)
            continue;
        CHECK(c.mtu == m && c.room >= m + 14 && c.room >= 1514 && 16 + c.room <= c.slot);
        CHECK(!(c.slot & (c.slot - 1)) && c.slots >= 4 && c.slots * c.slot <= 512 << 10);
    }
    /* small queues: two descriptors a slot */
    CHECK(!vnet_conf_parse(CFG, ALL, 1, RND, 8, &c) && c.slots == 4);
    CHECK(!vnet_conf_parse(CFG, ALL, 1, RND, 2, &c) && c.slots == 1);
    CHECK(vnet_conf_parse(CFG, ALL, 1, RND, 1, &c) == -1);
}

static void link(void)
{
    uint8_t g[12] = { 0 };
    CHECK(vnet_link_up(g, 0) && !vnet_link_up(g, VNET_F_STATUS));
    g[6] = 1;
    CHECK(vnet_link_up(g, VNET_F_STATUS));
    g[6] = 2;                       /* only "announce" */
    CHECK(!vnet_link_up(g, VNET_F_STATUS));
    g[6] = 3;
    CHECK(vnet_link_up(g, VNET_F_STATUS));
}

static void frames(void)
{
    struct vnet_conf m, l;
    uint8_t h[12] = { 0 };
    uint32_t n = 77;
    CHECK(!vnet_conf_parse(CFG, ALL, 1, RND, 256, &m) && !vnet_conf_parse(CFG, ALL, 0, RND, 256, &l));
    h[10] = 1;
    CHECK(vnet_rx_check(&m, h, 12 + 60, &n) == VNET_RX_OK && n == 60);
    CHECK(vnet_rx_check(&m, h, 12 + 14, &n) == VNET_RX_OK && n == 14);
    CHECK(vnet_rx_check(&m, h, 12 + 1514, &n) == VNET_RX_OK && n == 1514);
    n = 77;
    for (uint32_t u = 0; u < 12 + 14; u++)
        CHECK(vnet_rx_check(&m, h, u, &n) == VNET_RX_SHORT);
    CHECK(vnet_rx_check(&m, h, 12 + 1515, &n) == VNET_RX_LONG);
    CHECK(vnet_rx_check(&m, h, 0xffffffffu, &n) == VNET_RX_LONG);
    h[10] = 0;                      /* QEMU 11.1.3 leaves it 0 */
    CHECK(vnet_rx_check(&m, h, 72, &n) == VNET_RX_OK && n == 60);
    n = 77;
    h[10] = 2;
    CHECK(vnet_rx_check(&m, h, 72, &n) == VNET_RX_BUFFERS);
    h[10] = 1;
    h[11] = 1;
    CHECK(vnet_rx_check(&m, h, 72, &n) == VNET_RX_BUFFERS);
    /* a legacy header has no such field: those bytes aren't looked at */
    CHECK(vnet_rx_check(&l, h, 70, &n) == VNET_RX_OK && n == 60);
    n = 77;
    CHECK(vnet_rx_check(&l, h, 23, &n) == VNET_RX_SHORT);
    CHECK(vnet_rx_check(&l, h, 10 + 1515, &n) == VNET_RX_LONG);
    h[11] = 0;
    h[1] = 1;
    CHECK(vnet_rx_check(&m, h, 72, &n) == VNET_RX_GSO);
    h[1] = 0x80;
    CHECK(vnet_rx_check(&l, h, 70, &n) == VNET_RX_GSO);
    CHECK(n == 77);                 /* a refused frame gives no length */
    /* flags: not believed, not refused */
    h[1] = 0;
    h[0] = 0xff;
    CHECK(vnet_rx_check(&m, h, 72, &n) == VNET_RX_OK);
    /* an MTU below 1500 still has the room the spec asks for, but takes no
     * longer frames */
    uint8_t g[12];
    memcpy(g, CFG, 12);
    g[10] = 0;
    g[11] = 2;                      /* 512 */
    CHECK(!vnet_conf_parse(g, ALL, 1, RND, 256, &m) && m.room == 1514);
    CHECK(vnet_rx_check(&m, h, 12 + 526, &n) == VNET_RX_OK && vnet_rx_check(&m, h, 12 + 527, &n) == VNET_RX_LONG);
    /* anything at all: never a length outside the slot */
    srand(1);
    for (int i = 0; i < 1000000; i++) {
        for (int k = 0; k < 12; k++)
            h[k] = (uint8_t)(rand() % 5 ? 0 : rand());
        if (rand() % 2)
            h[10] = 1;
        uint32_t used = rand() % 3 ? (uint32_t)rand() % 2100 : (uint32_t)rand() * 2u;
        const struct vnet_conf *c = rand() % 2 ? &m : &l;
        if (vnet_rx_check(c, h, used, &n) == VNET_RX_OK)
            CHECK(n >= 14 && n == used - c->hdr && VNET_HDR_ROOM + n <= c->slot && n <= c->mtu + 14u);
    }
}

/* A change that leaves the link as it was, up: it went and came back before
 * we looked. */
static void link_news(void)
{
    CHECK(vnet_link_news(1, 0) && vnet_link_news(0, 1));
    CHECK(vnet_link_news(1, 1));
    CHECK(!vnet_link_news(0, 0));
}

int main(void)
{
    link_news();
    config();
    link();
    frames();
    CHECK_DONE("test_vnet");
}
