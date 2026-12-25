// virtio network device (N1, decision 034), written from the OASIS VIRTIO
// 1.3 specification, section 5.1 (read 2026-12-23; the parts without device
// access are in virtio_net_core.cpp): device id 1, receiveq 0, transmitq 1,
// every frame behind a virtio_net_hdr. Features: MAC, STATUS, MTU. No
// checksum or segmentation offload: the stack sums everything itself, so
// nothing the device says about a frame has to be believed.
//
// Receiving: the buffers in the ring are the driver's own and never leave
// it. A frame is copied, once and only as many bytes as the device says it
// wrote, into a buffer from the stack's pool and its slot goes straight back.
// So a pool filled by sockets nobody reads can't dry up the ring, a small
// frame costs little memory, and a device that writes to a slot after
// handing it over changes nothing the stack looks at.
//
// Sending: the stack's buffer itself, behind a constant header of zeros in
// a descriptor of its own (legacy devices may expect that framing). Slots
// come back when the device is done: at the next send, or by the thread.
//
// A device that breaks the ring's rules or asks for a reset is given up:
// interface down, device reset, buffers back once the reset finished.
//
// QEMU's names: virtio-net-device, virtio-net-pci. Our own code.
#include "kernel.h"
#include "pmm.h"
#include "random.h"
#include "virtio.h"
#include "virtio_net.h"
#include "vm.h"
#include "netk.h"
extern "C" {
#include "kmalloc.h"
#include "kmutex.h"
#include "thread.h"
}

namespace {

constexpr int MAX_NICS = NET_MAX_IF - 1;

enum { RX_BAD, RX_NOBUF, TX_FULL, TX_BAD, NCOUNT };

struct Nic {
    netk_dev dev;                        // first: poll gets this
    netk_count counts[NCOUNT];
    virtio_dev *v;
    vnet_conf c;
    uint8_t *rx;                         // c.slots slots of c.slot bytes
    uint64_t rx_phys;
    unsigned rx_order;
    kmutex tx_lock;                      // the transmit slots; inside the stack's lock
    pbuf *tx[VNET_TX_SLOTS];
    uint8_t tx_free[VNET_TX_SLOTS];
    unsigned ntx_free;
    volatile int dead;                   // it broke the rules: nothing more goes in or out
    int buried;                          // only the net thread
    volatile int look;                   // the configuration changed
};
Nic *nics[MAX_NICS];
int nnics;

// What precedes every frame we send: no flags, no segmentation (5.1.6.2).
alignas(16) const uint8_t tx_hdr[VNET_HDR_ROOM] = {};

void count(Nic *n, int what) { __atomic_fetch_add(&n->counts[what].n, 1, __ATOMIC_RELAXED); }
bool is_dead(Nic *n) { return __atomic_load_n(&n->dead, __ATOMIC_ACQUIRE) != 0; }
void die(Nic *n) { __atomic_store_n(&n->dead, 1, __ATOMIC_RELEASE); }

// Interrupts: only a word to the thread.
void on_used(virtio_dev *) { netk_wake(); }
void on_config(virtio_dev *v) {
    __atomic_store_n(&static_cast<Nic *>(v->priv)->look, 1, __ATOMIC_RELEASE);
    netk_wake();
}

// ---- sending ----

// tx_lock held: slots the device is done with.
void reclaim(Nic *n) {
    void *ck;
    uint32_t len;
    int r;
    while ((r = virtio_get_used(n->v, VNET_TXQ, &ck, &len)) == 1) {
        uintptr_t i = reinterpret_cast<uintptr_t>(ck);
        pb_free(n->tx[i]);
        n->tx[i] = nullptr;
        n->tx_free[n->ntx_free++] = static_cast<uint8_t>(i);
    }
    if (r < 0) die(n);
}

// The stack's lock is held.
int xmit(void *ctx, pbuf *b) {
    Nic *n = static_cast<Nic *>(ctx);
    int why = -1;
    kmutex_lock(&n->tx_lock);
    if (!is_dead(n)) reclaim(n);
    if (is_dead(n) || !b->len || b->len > n->c.mtu + VNET_ETH_HLEN) {
        why = TX_BAD;
    } else if (!n->ntx_free) {
        why = TX_FULL;                   // the device is behind: like any full queue, the frame is lost
    } else {
        unsigned i = n->tx_free[n->ntx_free - 1];
        vbuf d[2] = { { virt_to_phys(reinterpret_cast<uint64_t>(tx_hdr)), n->c.hdr, 0 },
                      { virt_to_phys(reinterpret_cast<uint64_t>(b->data)), b->len, 0 } };
        if (virtio_add(n->v, VNET_TXQ, d, 2, reinterpret_cast<void *>(static_cast<uintptr_t>(i)), 1) < 0) {
            why = TX_FULL;               // a queue shorter than our slots, or broken (reclaim will say)
        } else {
            n->tx[i] = b;
            n->ntx_free--;
        }
    }
    kmutex_unlock(&n->tx_lock);
    if (why < 0) return 0;
    count(n, why);
    pb_free(b);
    return -1;
}

// ---- receiving (the net thread) ----

int post(Nic *n, unsigned i) {
    uint64_t at = n->rx_phys + static_cast<uint64_t>(i) * n->c.slot;
    vbuf d[2] = { { at, n->c.hdr, 1 }, { at + VNET_HDR_ROOM, n->c.room, 1 } };
    return virtio_add(n->v, VNET_RXQ, d, 2, reinterpret_cast<void *>(static_cast<uintptr_t>(i)), 0) < 0 ? -1 : 0;
}

// The frame in slot i as a buffer of the stack's, or 0.
pbuf *collect(Nic *n, unsigned i, uint32_t used) {
    const uint8_t *slot = n->rx + static_cast<size_t>(i) * n->c.slot;
    uint8_t hdr[VNET_HDR_MODERN];
    uint32_t len;
    memcpy(hdr, slot, sizeof hdr);
    if (vnet_rx_check(&n->c, hdr, used, &len) != VNET_RX_OK) {
        count(n, RX_BAD);
        return nullptr;
    }
    pbuf *b = pb_alloc(net_pool(netk_stack()), 0, len, 0);
    if (!b) {
        count(n, RX_NOBUF);
        return nullptr;
    }
    memcpy(b->data, slot + VNET_HDR_ROOM, len);
    return b;
}

void bury(Nic *n) {
    n->buried = 1;
    netk_link(&n->dev, 0);               // first: whoever finds the interface down finds the link out
    net_if_set_up(netk_stack(), n->dev.ifindex, 0, netk_now());   // a send under way ends first
    int r = virtio_abandon(n->v);
    kprintf("c2o: net: net%d: the device broke the protocol; it is reset%s and the interface is dead\n",
            n->dev.ifindex - 2, r ? " (it never finished)" : "");
    if (r) return;                       // it may still read and write its buffers: they are kept
    kmutex_lock(&n->tx_lock);
    for (pbuf *&b : n->tx) {
        pb_free(b);
        b = nullptr;
    }
    kmutex_unlock(&n->tx_lock);
    pmm_free(n->rx_phys, n->rx_order);
    n->rx = nullptr;
}

int link_now(Nic *n) {
    uint8_t cfg[VNET_CFG_BYTES] = {};
    if ((n->v->features & VNET_F_STATUS) && virtio_cfg_read(n->v, VNET_CFG_STATUS, cfg + VNET_CFG_STATUS, 2) != 0)
        return n->dev.link;              // it never settles: as it was
    return vnet_link_up(cfg, n->v->features);
}

int poll(netk_dev *dev, int budget) {
    Nic *n = reinterpret_cast<Nic *>(dev);
    if (n->buried) return 0;
    if (__atomic_exchange_n(&n->look, 0, __ATOMIC_ACQ_REL) && !n->v->needs_reset) {
        int up = link_now(n);
        if (vnet_link_news(dev->link, up)) netk_link(dev, up);
    }
    int done = 0, r = 0;
    while (done < budget) {
        void *ck;
        uint32_t used;
        r = virtio_get_used(n->v, VNET_RXQ, &ck, &used);
        if (r != 1) break;
        done++;
        unsigned i = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ck));
        pbuf *b = collect(n, i, used);
        if (post(n, i) != 0) die(n);     // it had a place a moment ago
        if (b) net_input(netk_stack(), dev->ifindex, b, netk_now());
    }
    if (done) virtio_kick(n->v, VNET_RXQ);
    if (r < 0 || n->v->needs_reset) die(n);
    kmutex_lock(&n->tx_lock);
    if (!is_dead(n)) reclaim(n);
    kmutex_unlock(&n->tx_lock);
    if (is_dead(n)) {
        bury(n);
        return 0;
    }
    return done == budget;
}

// ---- start ----

int prepare(Nic *n) {
    virtio_dev *v = n->v;
    uint8_t cfg[VNET_CFG_BYTES] = {}, rnd[6];
    if (virtio_begin(v, vnet_features_want()) != 0) return -1;
    // Only the fields whose feature is there: the others may lie outside
    // the configuration space.
    if ((v->features & VNET_F_MAC) && virtio_cfg_read(v, VNET_CFG_MAC, cfg + VNET_CFG_MAC, 6) != 0) return -1;
    if ((v->features & VNET_F_STATUS) && virtio_cfg_read(v, VNET_CFG_STATUS, cfg + VNET_CFG_STATUS, 2) != 0) return -1;
    if ((v->features & VNET_F_MTU) && virtio_cfg_read(v, VNET_CFG_MTU, cfg + VNET_CFG_MTU, 2) != 0) return -1;
    random_bytes(rnd, sizeof rnd);
    if (virtio_queue_setup(v, VNET_RXQ, VQ_MAX) != 0 || virtio_queue_setup(v, VNET_TXQ, VQ_MAX) != 0) return -1;
    if (vnet_conf_parse(cfg, v->features, v->version >= 2, rnd, v->q[VNET_RXQ].size, &n->c) != 0) return -1;
    n->dev.link = vnet_link_up(cfg, v->features);
    // One block for all slots; fewer on a machine that has no such block.
    for (;; n->c.slots /= 2) {
        if (!n->c.slots) return -1;
        n->rx_order = 0;
        while ((PAGE_SIZE << n->rx_order) < static_cast<uint64_t>(n->c.slots) * n->c.slot) n->rx_order++;
        if ((n->rx_phys = pmm_alloc(n->rx_order))) break;
    }
    n->rx = reinterpret_cast<uint8_t *>(phys_to_virt(n->rx_phys));
    memset(n->rx, 0, PAGE_SIZE << n->rx_order);
    n->ntx_free = VNET_TX_SLOTS;
    for (unsigned i = 0; i < VNET_TX_SLOTS; i++) n->tx_free[i] = static_cast<uint8_t>(i);
    for (unsigned i = 0; i < n->c.slots; i++)
        if (post(n, i) != 0) return -1;
    return virtio_ready(v, on_used, on_config);
}

int start(virtio_dev *v) {
    if (nnics >= MAX_NICS || !netk_stack()) return -1;
    Nic *n = static_cast<Nic *>(kmalloc(sizeof(Nic)));
    if (!n) return -1;
    memset(n, 0, sizeof *n);
    n->v = v;
    v->priv = n;
    n->tx_lock = KMUTEX_INIT("virtio-net tx");
    static const char *const names[NCOUNT] = { "rx_bad", "rx_nobuf", "tx_full", "tx_bad" };
    for (int i = 0; i < NCOUNT; i++) n->counts[i].name = names[i];
    net_ifconf ic = {};
    int r = prepare(n);
    if (r == 0) {
        memcpy(ic.mac, n->c.mac, 6);
        ic.mtu = n->c.mtu;
        ic.ctx = n;
        ic.xmit = xmit;
        n->dev.driver = "virtio-net";
        n->dev.max_mtu = n->c.mtu;
        n->dev.poll = poll;
        n->dev.counts = n->counts;
        n->dev.ncounts = NCOUNT;
        r = netk_dev_add(&n->dev, &ic);
    }
    if (r != 0) {
        if (virtio_abandon(v) != 0) return -1;   // the reset never finished: its memory is kept
        if (n->rx_phys) pmm_free(n->rx_phys, n->rx_order);
        kfree(n);
        return -1;
    }
    nics[nnics++] = n;
    virtio_kick(v, VNET_RXQ);
    const uint8_t *m = n->c.mac;
    kprintf("c2o: net: net%d: virtio-net (%s), %02x:%02x:%02x:%02x:%02x:%02x%s, MTU %u, link %s, %u receive slots\n",
            n->dev.ifindex - 2, virtio_transport(v), m[0], m[1], m[2], m[3], m[4], m[5],
            n->c.mac_random ? " (random)" : "", n->c.mtu, n->dev.link ? "up" : "down", n->c.slots);
    return 0;
}

}  // namespace

extern "C" int virtio_net_test_kill(int i) {
    if (i < 0 || i >= nnics) return -1;
    die(nics[i]);
    netk_wake();
    return 0;
}

extern "C" int virtio_net_start_all(void) {
    int started = 0;
    for (int i = 0; virtio_dev *v = virtio_find(VIRTIO_ID_NET, i); i++) {
        if (v->claimed) continue;
        if (start(v) == 0) started++;
        else kprintf("c2o: net: virtio-net at %p failed to start\n", reinterpret_cast<void *>(v->phys));
    }
    return started;
}
