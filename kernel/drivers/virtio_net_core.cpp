// The pure part of the virtio network driver (virtio_net.h, which names the
// sources). Our own code.
#include "virtio_net.h"

namespace {
uint32_t le16(const uint8_t *p) { return p[0] | static_cast<uint32_t>(p[1]) << 8; }
}  // namespace

extern "C" uint64_t vnet_features_want(void) { return VNET_F_MAC | VNET_F_STATUS | VNET_F_MTU; }

extern "C" int vnet_conf_parse(const uint8_t *cfg, uint64_t features, int modern, const uint8_t rnd[6], unsigned qsize,
                               struct vnet_conf *c) {
    *c = vnet_conf{};
    c->hdr = modern ? VNET_HDR_MODERN : VNET_HDR_LEGACY;
    c->mtu = 1500;
    if (features & VNET_F_MTU) {
        uint32_t m = le16(cfg + VNET_CFG_MTU);
        if (m < 68) return -1;                     // 5.1.4.1: 68 to 65535
        c->mtu = static_cast<uint16_t>(m);
    }
    uint32_t any = 0;
    if (features & VNET_F_MAC)
        for (int i = 0; i < 6; i++) any |= c->mac[i] = cfg[VNET_CFG_MAC + i];
    if (!any || (c->mac[0] & 1)) {                 // none, or a group's: one of our own (5.1.4.2)
        for (int i = 0; i < 6; i++) c->mac[i] = rnd[i];
        c->mac[0] = static_cast<uint8_t>((rnd[0] & 0xfc) | 2);     // one card's, locally administered
        c->mac_random = 1;
    }
    c->room = c->mtu + VNET_ETH_HLEN;
    if (c->room < VNET_FRAME_MIN_ROOM) c->room = VNET_FRAME_MIN_ROOM;
    c->slot = 2048;
    while (c->slot < VNET_HDR_ROOM + c->room) c->slot *= 2;
    c->slots = qsize / 2;                          // a header and a frame descriptor each
    if (c->slots > VNET_RX_SLOTS) c->slots = VNET_RX_SLOTS;
    if (c->slots > VNET_RX_BYTES / c->slot) c->slots = VNET_RX_BYTES / c->slot;
    return c->slots ? 0 : -1;
}

extern "C" int vnet_link_up(const uint8_t *cfg, uint64_t features) {
    return !(features & VNET_F_STATUS) || (le16(cfg + VNET_CFG_STATUS) & VNET_S_LINK_UP);
}

// Up before and after: it was out in between (nothing else that we took the
// feature for can change), and what we knew of the network may be wrong.
extern "C" int vnet_link_news(int was, int now) { return was || now; }

// The flags byte is left alone: no checksum offload was taken, so nothing the
// device says about checksums is believed and the stack checks them all.
extern "C" int vnet_rx_check(const struct vnet_conf *c, const uint8_t hdr[VNET_HDR_MODERN], uint32_t used,
                             uint32_t *len) {
    if (used < c->hdr + VNET_ETH_HLEN) return VNET_RX_SHORT;
    uint32_t n = used - c->hdr;
    if (n > c->room || n > c->mtu + VNET_ETH_HLEN) return VNET_RX_LONG;
    if (hdr[1]) return VNET_RX_GSO;                // several segments in one: never negotiated
    // One buffer per frame, since MRG_RXBUF wasn't taken. The device must say
    // 1 (5.1.6.4.1); QEMU 11.1.3 leaves the field 0 (observed 2026-12-23).
    if (c->hdr == VNET_HDR_MODERN && le16(hdr + 10) > 1) return VNET_RX_BUFFERS;
    *len = n;
    return VNET_RX_OK;
}
