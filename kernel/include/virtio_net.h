/* The pure part of the virtio network driver (N1, decision 034): which
 * features we take, what the configuration says, how the receive memory is
 * cut up, and whether what the device handed back can be a frame. Written
 * from the OASIS VIRTIO 1.3 specification (CSD01), section 5.1, read
 * 2026-12-23. Host-tested (tests/host/net/test_vnet.c); the driver is
 * kernel/drivers/virtio_net.cpp. Our own code. */
#ifndef C2O_VIRTIO_NET_H
#define C2O_VIRTIO_NET_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define VIRTIO_ID_NET 1u               /* 5.1.1 */
#define VNET_RXQ 0                     /* 5.1.2: receiveq1, transmitq1 */
#define VNET_TXQ 1

/* 5.1.3: the feature bits we use. */
#define VNET_F_MTU    (1ull << 3)
#define VNET_F_MAC    (1ull << 5)
#define VNET_F_STATUS (1ull << 16)

/* 5.1.4: struct virtio_net_config: mac[6], le16 status, le16
 * max_virtqueue_pairs, le16 mtu. A field is there only with its feature. */
#define VNET_CFG_MAC    0
#define VNET_CFG_STATUS 6
#define VNET_CFG_MTU    10
#define VNET_CFG_BYTES  12
#define VNET_S_LINK_UP  1u

/* 5.1.6: flags, gso_type, hdr_len, gso_size, csum_start, csum_offset (10
 * bytes), then num_buffers: on modern devices always, on legacy ones only
 * with MRG_RXBUF, which we don't take. Always in a descriptor of its own. */
#define VNET_HDR_MODERN 12u
#define VNET_HDR_LEGACY 10u
#define VNET_HDR_ROOM   16u            /* what a receive slot keeps for it */

#define VNET_ETH_HLEN   14u
#define VNET_FRAME_MIN_ROOM 1514u      /* 5.1.6.3.1: at least 1526 bytes with the header */
#define VNET_RX_BYTES   (512u << 10)   /* receive memory per device, at most */
#define VNET_RX_SLOTS   128u
#define VNET_TX_SLOTS   128u

struct vnet_conf {
    uint8_t mac[6];
    uint8_t mac_random;                /* the device gave none that can be used */
    uint16_t mtu;                      /* 68..65535 */
    uint32_t hdr;                      /* bytes of header before a frame */
    uint32_t room;                     /* bytes a receive slot has for the frame */
    uint32_t slot;                     /* bytes of a whole slot, a power of two */
    uint32_t slots;                    /* how many */
};

uint64_t vnet_features_want(void);
/* cfg: VNET_CFG_BYTES of configuration (bytes whose feature isn't there are
 * ignored), rnd: 6 random bytes, for a device without a usable address;
 * qsize: descriptors in the receive queue. 0, or -1: not usable. */
int vnet_conf_parse(const uint8_t *cfg, uint64_t features, int modern, const uint8_t rnd[6], unsigned qsize,
                    struct vnet_conf *c);
/* Without STATUS the link counts as up. */
int vnet_link_up(const uint8_t *cfg, uint64_t features);
/* The device said that its configuration changed; the link was was, and is
 * now. 1: the stack must hear of it. */
int vnet_link_news(int was, int now);

/* What came back in a receive slot: hdr is our own copy of its header,
 * used the length the device wrote, header included. The frame's length in
 * *len and VNET_RX_OK, or why it can't be one. */
enum { VNET_RX_OK = 0, VNET_RX_SHORT, VNET_RX_LONG, VNET_RX_GSO, VNET_RX_BUFFERS };
int vnet_rx_check(const struct vnet_conf *c, const uint8_t hdr[VNET_HDR_MODERN], uint32_t used, uint32_t *len);

#ifdef __cplusplus
}
#endif
#endif
