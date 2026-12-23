/* Boot-time tests for G-utm part 1 (decision 028): c2o.test=
 *   pci-observe  the clean-room observations behind the PCI register
 *                numbers in docs/CLEANROOM.md: writable Command bits, the
 *                Status bit that goes with a capability list, the header
 *                type bit of a multi-function device, the Command bit that
 *                turns on memory decoding, the interrupt pin byte. Run with
 *                virtio-rng-pci at 00:01.0, pci-testdev at 00:02.0 and a
 *                multi-function pair at 00:03.0/00:03.1 (tests/boot/cases.d/pci.sh).
 *   pci-enum     every virtio function the PCI core found: its common
 *                configuration through pci_cap_next and pci_bar_map, and
 *                num_queues read from it (a 16-bit read: QEMU answers a
 *                32-bit read at 0x10 with that field's 0 upper half)
 * Only facts from public documents are used to find things: the ECAM
 * formula (Arm BSA), the type 0 header offsets (AMD PG213), BAR sizing and
 * the space bits (IEEE 1275 PCI binding), the capability header and the
 * vendor capability (virtio 1.3, 4.1.4). Everything else is measured. */
#include "fdt.h"
#include "kernel.h"
#include "kfmt.h"
#include "kmalloc.h"
#include "ktest.h"
#include "mmio.h"
#include "pci.h"
#include "pmm.h"
#include "thread.h"
#include "virtio.h"
#include "virtio_pci.h"
#include "vm.h"

static uintptr_t ecam;

static uint32_t rd(unsigned dev, unsigned fn, unsigned off) {
    return mmio_read32(ecam + ((uintptr_t)dev << 15 | (uintptr_t)fn << 12 | off));
}
static void wr(unsigned dev, unsigned fn, unsigned off, uint32_t v) {
    mmio_write32(ecam + ((uintptr_t)dev << 15 | (uintptr_t)fn << 12 | off), v);
}
static uint8_t rd8(unsigned dev, unsigned fn, unsigned off) {
    return (uint8_t)(rd(dev, fn, off & ~3u) >> (8 * (off & 3)));
}

static void observe(const struct fdt *f) {
    int host = fdt_find_compatible(f, "pci-host-ecam-generic", -1);
    uint64_t base, size;
    struct fdt_pci_window w[4];
    int nw;
    if (host < 0 || fdt_reg(f, host, 0, &base, &size) || (nw = fdt_pci_windows(f, host, w, 4)) < 0) {
        kprintf("c2o: pci-observe: no host bridge\n");
        return;
    }
    ecam = ioremap(base, 1u << 20);                     /* bus 0 */
    kprintf("c2o: pci-observe: ECAM at 0x%lx\n", (unsigned long)base);
    for (unsigned d = 0; d < 32; d++)
        for (unsigned fn = 0; fn < 8; fn++) {
            uint32_t id = rd(d, fn, 0);
            if (id == 0xffffffffu) continue;
            kprintf("c2o: pci-observe: 00:%02x.%u id 0x%08x dword04 0x%08x dword08 0x%08x dword0c 0x%08x "
                    "cap 0x%02x dword3c 0x%08x\n", d, fn, id, rd(d, fn, 4), rd(d, fn, 8), rd(d, fn, 0xc),
                    rd8(d, fn, 0x34), rd(d, fn, 0x3c));
        }
    /* Conclusions over every function present: the Status bits (dword
     * 0x04, upper half) that are set exactly when the capability pointer
     * is not 0; the header-type bits (byte 0x0e) set only on function 0
     * of a device that has more functions; the interrupt pin byte (0x3d). */
    uint32_t cap_bits = 0xffff, mf_bits = 0xff, single_bits = 0;
    for (unsigned d = 0; d < 32; d++)
        for (unsigned fn = 0; fn < 8; fn++) {
            if (rd(d, fn, 0) == 0xffffffffu) continue;
            uint32_t st = rd(d, fn, 4) >> 16;
            uint32_t want = rd8(d, fn, 0x34) ? 0xffff : 0;
            cap_bits &= ~(st ^ want);
            uint8_t ht = rd8(d, fn, 0x0e);
            int more = 0;
            for (unsigned g = 1; fn == 0 && g < 8; g++) more |= rd(d, g, 0) != 0xffffffffu;
            if (fn == 0 && more) mf_bits &= ht;
            else single_bits |= ht;
        }
    mf_bits &= ~single_bits;
    kprintf("c2o: pci-observe: capability list = Status bits 0x%04x\n", cap_bits);
    kprintf("c2o: pci-observe: more functions = header type bits 0x%02x\n", mf_bits);
    kprintf("c2o: pci-observe: 00:01.0 interrupt pin byte %u, line byte %u\n", rd8(1, 0, 0x3d), rd8(1, 0, 0x3c));
    /* Which bits of dword 0x04 can be written: all ones, then all zeros. */
    for (unsigned d = 1; d <= 2; d++) {
        uint32_t old = rd(d, 0, 4);
        wr(d, 0, 4, 0xffffffffu);
        uint32_t ones = rd(d, 0, 4);
        wr(d, 0, 4, 0);
        uint32_t zeros = rd(d, 0, 4);
        kprintf("c2o: pci-observe: 00:%02x.0 dword04 was 0x%08x, after ones 0x%08x, after zeros 0x%08x\n",
                d, old, ones, zeros);
        kprintf("c2o: pci-observe: 00:%02x.0 writable Command bits 0x%04x\n", d, (ones ^ zeros) & 0xffff);
    }
    /* Memory decoding: find virtio's common configuration (vendor
     * capability cfg_type 1) on 00:01.0, put its BAR in the 32-bit window,
     * then set one Command bit at a time and read num_queues (common
     * config offset 0x12, virtio 1.3 4.1.4.3). */
    unsigned bar = 99;
    uint32_t off = 0;
    for (unsigned p = rd8(1, 0, 0x34), guard = 0; p >= 0x40 && guard < 48; p = rd8(1, 0, p + 1), guard++)
        if (rd8(1, 0, p) == 0x09 && rd8(1, 0, p + 3) == 1) { bar = rd8(1, 0, p + 4); off = rd(1, 0, p + 8); break; }
    if (bar > 5) { kprintf("c2o: pci-observe: no common config\n"); return; }
    unsigned r = 0x10 + 4 * bar;
    uint32_t lo = rd(1, 0, r);
    wr(1, 0, r, 0xffffffffu);
    uint32_t mask = rd(1, 0, r);
    int is64 = ((lo >> 1) & 3) == 2;                     /* IEEE 1275: type 10 = 64-bit */
    uint32_t himask = 0xffffffffu;
    if (is64) { wr(1, 0, r + 4, 0xffffffffu); himask = rd(1, 0, r + 4); }
    uint64_t m = (uint64_t)himask << 32 | (mask & ~0xfu);
    uint64_t bsize = ~m + 1;
    if (!is64) bsize &= 0xffffffffu;
    uint64_t cpu = 0, pci = 0;
    for (int i = 0; i < nw; i++)
        if (w[i].space == FDT_PCI_MEM32) { pci = (w[i].pci + bsize - 1) & ~(bsize - 1); cpu = w[i].cpu + (pci - w[i].pci); }
    kprintf("c2o: pci-observe: common config in BAR%u at +0x%x, BAR raw 0x%08x mask 0x%08x %s, size 0x%lx, placed at 0x%lx\n",
            bar, off, lo, mask, is64 ? "64-bit" : "32-bit", (unsigned long)bsize, (unsigned long)cpu);
    wr(1, 0, r, (uint32_t)pci);
    if (is64) wr(1, 0, r + 4, (uint32_t)(pci >> 32));
    uintptr_t va = ioremap(cpu, bsize);
    uint32_t decode_bits = 0;
    for (unsigned k = 0; k < 16; k++) {
        wr(1, 0, 4, 1u << k);
        if (!(rd(1, 0, 4) & (1u << k))) continue;           /* not writable */
        uint32_t v[8];
        for (int i = 0; i < 8; i++) v[i] = mmio_read32(va + off + 4 * i);
        kprintf("c2o: pci-observe: Command bit %u alone: common config %08x %08x %08x %08x %08x %08x %08x %08x\n",
                k, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
        int all_ones = 1;
        for (int i = 0; i < 8; i++) all_ones &= v[i] == 0xffffffffu;
        if (!all_ones) decode_bits |= 1u << k;
    }
    kprintf("c2o: pci-observe: memory decoding = Command bits 0x%04x\n", decode_bits);
    wr(1, 0, 4, 0);
    kprintf("c2o: pci-observe: done\n");
}

/* c2o.test=bridge-observe: the type 1 (bridge) registers, measured.
 * Run with a pcie-root-port at 00:04.0 with a virtio-rng-pci behind it, and
 * a second one at 00:05.0 with a pcie-pci-bridge behind it and a
 * virtio-rng-pci at device 1 behind that (tests/boot/cases.d/pci.sh). Only the type 1 layout in AMD PG213 Table 1
 * says where to look; which byte does what is decided by what reaches the
 * device behind the bridge. Buses 0-3 of ECAM are mapped. */
static uint32_t rdb(unsigned bus, unsigned dev, unsigned fn, unsigned off) {
    return mmio_read32(ecam + ((uintptr_t)bus << 20 | (uintptr_t)dev << 15 | (uintptr_t)fn << 12 | off));
}
static void wrb(unsigned bus, unsigned dev, unsigned fn, unsigned off, uint32_t v) {
    mmio_write32(ecam + ((uintptr_t)bus << 20 | (uintptr_t)dev << 15 | (uintptr_t)fn << 12 | off), v);
}
/* Which of buses 1-3 shows a function at device 0 or 1 (bit n-1 for bus n). */
static unsigned seen_buses(void) {
    unsigned m = 0;
    for (unsigned b = 1; b <= 3; b++)
        m |= (rdb(b, 0, 0, 0) != 0xffffffffu || rdb(b, 1, 0, 0) != 0xffffffffu) << (b - 1);
    return m;
}

static void observe_bridge(const struct fdt *f) {
    int host = fdt_find_compatible(f, "pci-host-ecam-generic", -1);
    uint64_t base, size;
    struct fdt_pci_window w[4];
    int nw;
    if (host < 0 || fdt_reg(f, host, 0, &base, &size) || (nw = fdt_pci_windows(f, host, w, 4)) < 0) {
        kprintf("c2o: pci-observe: no host bridge\n");
        return;
    }
    ecam = ioremap(base, 4u << 20);                     /* buses 0-3 */
    const unsigned B = 4;                               /* the bridge at 00:04.0 */
    /* pci_init has numbered the buses: back to 0 first (the PCI bridge,
     * found behind 00:05.0, then both root ports). */
    for (unsigned b = 1; b <= 3; b++)
        if ((rdb(b, 0, 0, 0xc) >> 16 & 0x7f) == 1) wrb(b, 0, 0, 0x18, 0);
    for (unsigned d = B; d <= 5; d++) {                 /* and both root ports off, windows closed */
        wrb(0, d, 0, 4, 0);
        wrb(0, d, 0, 0x18, 0);
        wrb(0, d, 0, 0x20, 0x0000fff0u);
        wrb(0, d, 0, 0x24, 0x0000fff0u);
    }
    kprintf("c2o: pci-observe: 00:04.0 id 0x%08x header type byte 0x%02x\n", rdb(0, B, 0, 0),
            (rdb(0, B, 0, 0xc) >> 16) & 0xff);
    /* Every header dword: its value, then all ones and all zeros written. */
    uint32_t ones[16], zeros[16];
    for (unsigned d = 1; d < 16; d++) {
        unsigned off = 4 * d;
        uint32_t old = rdb(0, B, 0, off);
        wrb(0, B, 0, off, 0xffffffffu);
        ones[d] = rdb(0, B, 0, off);
        wrb(0, B, 0, off, 0);
        zeros[d] = rdb(0, B, 0, off);
        wrb(0, B, 0, off, old);
        kprintf("c2o: pci-observe: bridge dword %02x was 0x%08x, after ones 0x%08x, after zeros 0x%08x\n", off, old,
                ones[d], zeros[d]);
    }
    /* Bus numbers: dword 0x18. Set one byte at a time to 1 and see which
     * bus shows the device behind the bridge; then, with that byte at 2,
     * which other byte must reach 2 for bus 2 to answer. */
    unsigned sec = 9, sub = 9;
    for (unsigned k = 0; k < 4; k++) {
        wrb(0, B, 0, 0x18, 1u << (8 * k));
        unsigned m = seen_buses();
        kprintf("c2o: pci-observe: dword18 0x%08x: device seen on buses mask 0x%x\n", 1u << (8 * k), m);
        if (m == 1 && sec == 9) sec = k;
    }
    /* One level deeper: 00:05.0 with secondary 1 reaches the PCI bridge at
     * 01:00.0; that one with secondary 2 has the rng at 02:01.0. Bus 2 is
     * reached through 00:05.0 only when the right byte of its dword 0x18
     * reaches 2. */
    const unsigned B2 = 5;
    wrb(0, B, 0, 0x18, 0);
    if (sec < 4) {
        wrb(0, B2, 0, 0x18, 1u << (8 * sec));
        kprintf("c2o: pci-observe: 01:00.0 id 0x%08x header type byte 0x%02x\n", rdb(1, 0, 0, 0),
                (rdb(1, 0, 0, 0xc) >> 16) & 0xff);
        wrb(1, 0, 0, 0x18, 2u << (8 * sec));
        for (unsigned off = 0x10; off <= 0x24; off += 4) {
            uint32_t old = rdb(1, 0, 0, off);
            wrb(1, 0, 0, off, 0xffffffffu);
            uint32_t o = rdb(1, 0, 0, off);
            wrb(1, 0, 0, off, old);
            kprintf("c2o: pci-observe: 01:00.0 dword %02x was 0x%08x, after ones 0x%08x\n", off, old, o);
        }
        for (unsigned k = 0; k < 4; k++) {
            if (k == sec) continue;
            wrb(0, B2, 0, 0x18, 1u << (8 * sec));
            unsigned lo = seen_buses();
            wrb(0, B2, 0, 0x18, 1u << (8 * sec) | 2u << (8 * k));
            unsigned hi = seen_buses();
            kprintf("c2o: pci-observe: 00:05.0 secondary 1, byte %u at 0 then 2: buses mask 0x%x then 0x%x\n", k,
                    lo, hi);
            if (!(lo & 2) && (hi & 2) && sub == 9) sub = k;
        }
        wrb(1, 0, 0, 0x18, 0);
        wrb(0, B2, 0, 0x18, 0);
    }
    kprintf("c2o: pci-observe: secondary bus = byte 0x%02x, subordinate bus = byte 0x%02x\n", 0x18 + sec, 0x18 + sub);
    if (sec > 3 || sub > 3) return;
    wrb(0, B, 0, 0x18, 1u << (8 * sec) | 1u << (8 * sub));     /* the device at 01:00.0 */
    /* A 32-bit non-prefetchable BAR behind the bridge: virtio-rng-pci's
     * BAR1 (4 KiB). Put it at the 32-bit window's start + 1 MiB, turn its
     * memory decoding on, and read it through the bridge as the bridge's
     * Command and its window dword 0x20 change. */
    uint64_t w32 = 0, c32 = 0;
    for (int i = 0; i < nw; i++)
        if (w[i].space == FDT_PCI_MEM32) { w32 = w[i].pci; c32 = w[i].cpu; }
    uint64_t at = w32 + 0x100000;
    wrb(1, 0, 0, 0x14, (uint32_t)at);
    wrb(1, 0, 0, 4, PCI_CMD_MEMORY);
    uintptr_t va = ioremap(c32 + (at - w32), 0x1000);
    uint32_t mb = (uint32_t)(at >> 20);
    struct { const char *what; uint32_t cmd, d20; } t[] = {
        { "window off, Command 0", 0, 0x0000fff0u },
        { "window at the BAR's MiB, Command 0", 0, (mb << 4) | (mb << 20) },
        { "window at the BAR's MiB, Command memory", PCI_CMD_MEMORY, (mb << 4) | (mb << 20) },
        { "window one MiB above, Command memory", PCI_CMD_MEMORY, ((mb + 1) << 4) | ((mb + 1) << 20) },
        { "window one MiB below, Command memory", PCI_CMD_MEMORY, ((mb - 1) << 4) | ((mb - 1) << 20) },
        { "window from one MiB below to the BAR's MiB", PCI_CMD_MEMORY, ((mb - 1) << 4) | (mb << 20) },
        { "base above limit", PCI_CMD_MEMORY, ((mb + 1) << 4) | ((mb - 1) << 20) },
    };
    unsigned reach = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        wrb(0, B, 0, 0x20, t[i].d20);
        wrb(0, B, 0, 4, t[i].cmd);
        uint32_t v = mmio_read32(va);
        int ok = v != 0xffffffffu;
        reach |= (unsigned)ok << i;
        kprintf("c2o: pci-observe: %s (dword20 0x%08x): BAR reads 0x%08x\n", t[i].what, t[i].d20, v);
    }
    /* Reached only in cases 2 and 5: the bridge's memory decoding is the same
     * Command bit, base bits 15:4 and limit bits 31:20 are address bits
     * 31:20, the limit inclusive, base above limit closed. */
    kprintf("c2o: pci-observe: memory window %s\n",
            reach == (1u << 2 | 1u << 5) ? "= dword 0x20, base in bits 15:4, limit in bits 31:20, 1 MiB units, limit inclusive"
                                         : "not as expected");
    /* The prefetchable window, dword 0x24 (+ upper halves 0x28, 0x2c): the
     * rng's BAR4 (64-bit prefetchable, 16 KiB) at the 64-bit window's start
     * + 1 MiB, reached only when both halves say so. */
    uint64_t w64 = 0, c64 = 0;
    for (int i = 0; i < nw; i++)
        if (w[i].space == FDT_PCI_MEM64) { w64 = w[i].pci; c64 = w[i].cpu; }
    if (!w64) { kprintf("c2o: pci-observe: no 64-bit window\n"); kprintf("c2o: pci-observe: done\n"); return; }
    at = w64 + 0x100000;
    wrb(0, B, 0, 0x20, 0x0000fff0u);                    /* memory window closed (base above limit) */
    wrb(1, 0, 0, 0x20, (uint32_t)at | 0xc);
    wrb(1, 0, 0, 0x24, (uint32_t)(at >> 32));
    va = ioremap(c64 + (at - w64), 0x4000);
    mb = (uint32_t)(at >> 20) & 0xfff;
    uint32_t up = (uint32_t)(at >> 32);
    struct { const char *what; uint32_t d24, d28, d2c; } p[] = {
        { "prefetch window at the BAR's MiB, upper halves 0", (mb << 4) | (mb << 20), 0, 0 },
        { "prefetch window at the BAR's MiB, upper halves set", (mb << 4) | (mb << 20), up, up },
        { "prefetch window one MiB above", ((mb + 1) << 4) | ((mb + 1) << 20), up, up },
        { "prefetch window, upper limit one below", (mb << 4) | (mb << 20), up, up - 1 },
    };
    reach = 0;
    for (unsigned i = 0; i < sizeof p / sizeof p[0]; i++) {
        wrb(0, B, 0, 0x24, p[i].d24);
        wrb(0, B, 0, 0x28, p[i].d28);
        wrb(0, B, 0, 0x2c, p[i].d2c);
        uint32_t v = mmio_read32(va);
        reach |= (unsigned)(v != 0xffffffffu) << i;
        kprintf("c2o: pci-observe: %s (0x%08x 0x%08x 0x%08x): BAR reads 0x%08x\n", p[i].what, p[i].d24, p[i].d28,
                p[i].d2c, v);
    }
    kprintf("c2o: pci-observe: prefetchable window %s, 64-bit bits 0x%x\n",
            reach == 2u ? "= dword 0x24 like 0x20, upper address halves 0x28 (base) and 0x2c (limit)"
                        : "not as expected",
            zeros[9] & 0xf);
    wrb(0, B, 0, 4, 0);
    kprintf("c2o: pci-observe: done\n");
}

static uint16_t read16(uintptr_t a) {
    uint32_t v;
    __asm__ volatile("ldrh %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
    return (uint16_t)v;
}

static void enumerate(void) {
    int virtio = 0;
    for (int i = 0; i < pci_count(); i++) {
        const struct pci_func *fn = pci_get(i);
        if (fn->vendor != 0x1af4) continue;
        virtio++;
        uint8_t id;
        uint32_t p;
        for (p = pci_cap_next_k(fn->bdf, 0, &id); p; p = pci_cap_next_k(fn->bdf, p, &id))
            if (id == 0x09 && (pci_cfg_read(fn->bdf, p) >> 24) == 1) break;   /* cfg_type 1: common */
        if (!p) {
            kprintf("c2o: test: pci-enum: %02x:%02x.%u: no common configuration\n", PCI_BUS(fn->bdf),
                    PCI_DEV(fn->bdf), PCI_FN(fn->bdf));
            continue;
        }
        unsigned bar = pci_cfg_read(fn->bdf, p + 4) & 0xff;
        uint32_t off = pci_cfg_read(fn->bdf, p + 8);
        uintptr_t va = bar < 6 ? pci_bar_map(fn, (int)bar) : 0;
        if (!va || (uint64_t)off + 0x14 > fn->bar[bar].size) {
            kprintf("c2o: test: pci-enum: %02x:%02x.%u: BAR%u not mapped\n", PCI_BUS(fn->bdf), PCI_DEV(fn->bdf),
                    PCI_FN(fn->bdf), bar);
            continue;
        }
        kprintf("c2o: test: pci-enum: %02x:%02x.%u %04x:%04x common config in BAR%u, num_queues %u\n",
                PCI_BUS(fn->bdf), PCI_DEV(fn->bdf), PCI_FN(fn->bdf), fn->vendor, fn->device, bar,
                read16(va + off + 0x12));
    }
    /* A BAR that isn't placed, or no such function: nothing to map. */
    struct pci_func none = { 0 };
    int bad = pci_bar_map(&none, 0) != 0 || pci_bar_map(0, 0) != 0 || pci_get(pci_count()) != 0 || pci_get(-1) != 0;
    kprintf("c2o: test: pci-enum: %d virtio function%s, %s\n", virtio, virtio == 1 ? "" : "s",
            bad ? "FAILED the bounds" : "bounds ok");
}

/* ---- intx-observe (P3): bus mastering and INTx through bridges ----
 * Every virtio-rng function is driven by hand (virtio 1.3 4.1.4-4.1.5,
 * split queues 2.7) with one 16-byte request, before any driver starts.
 * Measured: whether the request completes with the function's Command
 * bit 2 never written, written off while running, and on before the
 * start (the bridges' bit 2 is only read back: C2O never wrote it); which GIC SPI
 * goes pending (GICD_ISPENDR, Arm IHI 0069, offset 0x200) when the device
 * raises its interrupt; what Command bit 10 does to that; what the Status
 * half's bit 3 shows; and that reading the ISR byte lowers it again. Also
 * printed: the interrupt-map answer (fdt_pci_intx) for the first-bus
 * device above the function, for pins A-D. */
static uintptr_t gicd;

static void pending_spis(uint32_t *out) {
    for (unsigned i = 1; i < 32; i++) out[i] = mmio_read32(gicd + 0x200 + 4 * i);
}

/* The one SPI pending in now and not in before; 0 for none, ~0 for more. */
static uint32_t new_spi(const uint32_t *before, const uint32_t *now) {
    uint32_t got = 0;
    for (unsigned i = 1; i < 32; i++)
        for (unsigned b = 0; b < 32; b++)
            if ((now[i] >> b & 1) && !(before[i] >> b & 1)) got = got ? ~0u : 32 * i + b;
    return got;
}

static int wait_used(struct virtq *q) {
    for (int t = 0; t < 100; t++) {
        void *ck;
        uint32_t len;
        int r = virtq_get_used(q, &ck, &len);
        if (r) return r;
        thread_sleep_ms(1);
    }
    return 0;
}

static void set_cmd(uint32_t bdf, uint32_t set, uint32_t clear) {
    uint32_t v = pci_cfg_read(bdf, PCI_CMD_STATUS) & 0xffff;
    pci_cfg_write(bdf, PCI_CMD_STATUS, (v | set) & ~clear);
}

struct vdev {
    uintptr_t common, isr, notify;
    uint64_t page;
    unsigned n;
};
static struct virtq *qp;                                    /* 3.6 KiB: on the heap */
#define q (*qp)

static uint16_t queue_vec = 0xffff;                        /* queue 0's MSI-X vector; 0xffff: not written */

/* Reset, then up to DRIVER_OK with queue 0 of at most 4 entries in an
 * 8 KiB block (virtq_bytes: the used ring starts at 4096). */
static void up(struct vdev *v, const struct virtio_pci_layout *l) {
    mmio_write8(v->common + VPC_STATUS, 0);
    for (int t = 0; t < 1000 && mmio_read8(v->common + VPC_STATUS); t++) {}
    mmio_read8(v->isr);
    mmio_write8(v->common + VPC_STATUS, 1 | 2);
    mmio_write32(v->common + VPC_GFSELECT, 0);
    mmio_write32(v->common + VPC_GF, 0);
    mmio_write32(v->common + VPC_GFSELECT, 1);
    mmio_write32(v->common + VPC_GF, 1);                    /* VIRTIO_F_VERSION_1 */
    mmio_write8(v->common + VPC_STATUS, 1 | 2 | 8);
    mmio_write16(v->common + VPC_Q_SELECT, 0);
    v->n = mmio_read16(v->common + VPC_Q_SIZE) < 4 ? 1 : 4;
    memset((void *)phys_to_virt(v->page), 0, 8192);
    virtq_init(&q, v->n, (void *)phys_to_virt(v->page), v->page);
    mmio_write16(v->common + VPC_Q_SIZE, (uint16_t)v->n);
    uint64_t a[3] = { v->page, v->page + virtq_avail_off(v->n), v->page + virtq_used_off(v->n) };
    for (int k = 0; k < 3; k++) {
        mmio_write32(v->common + VPC_Q_DESC + 8 * k, (uint32_t)a[k]);
        mmio_write32(v->common + VPC_Q_DESC + 8 * k + 4, (uint32_t)(a[k] >> 32));
    }
    if (queue_vec != 0xffff) {
        mmio_write16(v->common + VPC_Q_MSIX, queue_vec);
        if (mmio_read16(v->common + VPC_Q_MSIX) != queue_vec) kprintf("c2o: msix-observe: vector refused\n");
    }
    uint32_t qn = 0;
    if (virtio_pci_notify_at(l, mmio_read16(v->common + VPC_Q_NOTIFY_OFF), &qn) != 0)
        kprintf("c2o: intx-observe: queue 0's notify address is outside the structure\n");
    v->notify = v->notify - l->notify.off + qn;             /* notify was the structure's start */
    mmio_write16(v->common + VPC_Q_ENABLE, 1);
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_write8(v->common + VPC_STATUS, 1 | 2 | 8 | 4);
}

/* One 16-byte request; 1 if it came back within 100 ms. */
static int request(struct vdev *v) {
    struct vbuf b = { v->page + 6144, 16, 1 };
    if (virtq_add(&q, &b, 1, &q) < 0) return -1;
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_write16(v->notify, 0);
    return wait_used(&q);
}

static void observe_one(const struct fdt *f, int host, int i) {
    const struct pci_func *fn = pci_get(i);
    struct virtio_pci_layout l;
    char where[16];
    ksnprintf(where, sizeof where, "%02x:%02x.%u", PCI_BUS(fn->bdf), PCI_DEV(fn->bdf), PCI_FN(fn->bdf));
    if (virtio_pci_find(pci_kcfg(), fn, &l) != 0) {
        kprintf("c2o: intx-observe: %s: no virtio structures\n", where);
        return;
    }
    uintptr_t bars[6] = { 0 };                              /* each BAR mapped once (ioremap space is finite) */
    const struct virtio_pci_region *rs[3] = { &l.common, &l.isr, &l.notify };
    for (int k = 0; k < 3; k++)
        if (!bars[rs[k]->bar] && !(bars[rs[k]->bar] = pci_bar_map(fn, rs[k]->bar))) {
            kprintf("c2o: intx-observe: %s: can't map BAR%u\n", where, rs[k]->bar);
            return;
        }
    struct vdev v = { bars[l.common.bar] + l.common.off, bars[l.isr.bar] + l.isr.off,
                      bars[l.notify.bar] + l.notify.off, pmm_alloc(1), 0 };
    if (!v.page) {
        kprintf("c2o: intx-observe: %s: out of memory\n", where);
        return;
    }
    uintptr_t notify0 = v.notify;
    int bridges = 0;
    uint32_t br_master = 0;                                  /* bit 2 as read back from every bridge above */
    for (int j = fn->up; j; j = pci_get(j - 1)->up) {
        bridges++;
        br_master |= pci_cfg_read(pci_get(j - 1)->bdf, PCI_CMD_STATUS) & 4;
    }
    set_cmd(fn->bdf, 0, 0x400);                             /* pci_program leaves INTx off */

    /* Bus mastering. (1) Command bit 2 never written. (2) Then Command
     * written with bit 2 off while running. (3) A fresh start with bit 2
     * on in the function only. */
    up(&v, &l);
    int never = request(&v);
    uint8_t st1 = mmio_read8(v.common + VPC_STATUS);
    set_cmd(fn->bdf, 0, 4);
    uint8_t st2 = mmio_read8(v.common + VPC_STATUS);
    int written_off = request(&v);
    v.notify = notify0;
    set_cmd(fn->bdf, 4, 0);
    up(&v, &l);
    uint32_t before[32], now[32];
    pending_spis(before);
    int fn_on = request(&v);
    uint8_t st3 = mmio_read8(v.common + VPC_STATUS);
    kprintf("c2o: intx-observe: %s (%d bridge%s above, their bit 2 %s): bit 2 never written: done %d, status 0x%02x; "
            "written off: status 0x%02x, done %d; on before the start: done %d, status 0x%02x\n", where, bridges,
            bridges == 1 ? "" : "s", br_master ? "on" : "off", never, st1, st2, written_off, fn_on, st3);

    /* The interrupt of that last request: which SPI, Command bit 10,
     * Status bit 3, the ISR. */
    pending_spis(now);
    uint32_t spi = new_spi(before, now);
    uint32_t st_on = pci_cfg_read(fn->bdf, PCI_CMD_STATUS) >> 16 & 0x08;
    set_cmd(fn->bdf, 0x400, 0);
    pending_spis(now);
    uint32_t with10 = new_spi(before, now);
    uint32_t st_10 = pci_cfg_read(fn->bdf, PCI_CMD_STATUS) >> 16 & 0x08;
    set_cmd(fn->bdf, 0, 0x400);
    pending_spis(now);
    uint32_t back = new_spi(before, now);
    uint8_t isr_v = mmio_read8(v.isr);
    pending_spis(now);
    uint32_t after = new_spi(before, now);
    uint32_t st_off = pci_cfg_read(fn->bdf, PCI_CMD_STATUS) >> 16 & 0x08;
    kprintf("c2o: intx-observe: %s pin %c: pending SPI %u; bit 10 on: %u; off again: %u; ISR 0x%02x, then: %u; "
            "status bit 3: %s, with bit 10 %s, after the ISR read %s\n", where, "-ABCD"[fn->pin], spi, with10,
            back, isr_v, after, st_on ? "on" : "off", st_10 ? "on" : "off", st_off ? "on" : "off");
    int top = i;
    while (pci_get(top)->up) top = pci_get(top)->up - 1;
    uint32_t tb = pci_get(top)->bdf, m[4];
    for (uint32_t p = 1; p <= 4; p++) {
        int edge;
        if (fdt_pci_intx(f, host, tb << 8, p, &m[p - 1], &edge)) m[p - 1] = 0;
    }
    kprintf("c2o: intx-observe: %s: first-bus device %02x: interrupt-map A %u B %u C %u D %u\n", where,
            PCI_DEV(tb), m[0], m[1], m[2], m[3]);

    /* Back as found: reset, bus mastering off again. */
    mmio_write8(v.common + VPC_STATUS, 0);
    for (int t = 0; t < 1000 && mmio_read8(v.common + VPC_STATUS); t++) {}
    mmio_read8(v.isr);
    set_cmd(fn->bdf, 0, 4);
    pmm_free(v.page, 1);
}

static void observe_intx(const struct fdt *f) {
    int host = fdt_find_compatible(f, "pci-host-ecam-generic", -1);
    int gic = fdt_find_compatible(f, "arm,gic-v3", -1);
    uint64_t base, size;
    if (host < 0 || gic < 0 || fdt_reg(f, gic, 0, &base, &size)) {
        kprintf("c2o: intx-observe: no host bridge or GICv3\n");
        return;
    }
    gicd = ioremap(base, 0x10000);
    if (!qp && !(qp = kmalloc(sizeof *qp))) return;
    for (int i = 0; i < pci_count(); i++) {
        const struct pci_func *fn = pci_get(i);
        if (fn->decode && virtio_pci_type(fn->vendor, fn->device) == 4) observe_one(f, host, i);
    }
    kprintf("c2o: intx-observe: done\n");
}

/* ---- msix-observe (P4): MSI-X and the GICv2m frame ----
 * Three virtio-rng-pci functions, first bus: device 2 with vectors=3,
 * device 3 with vectors=0, device 4 with more vectors (2048), on a machine with
 * msi=gicv2m, before any driver. Known from public documents: an MSI is a
 * memory write (Arm BSA E.4); a table entry is address low, address high,
 * data, vector control with bit 0 the mask (AMD PG195); a v2m frame has a
 * register that raises the SPI whose number is written to it (Arm SBSA
 * 3.1); a queue's vector is queue_msix_vector (virtio 1.3 4.1.4.3).
 * Measured: which capability comes and goes with vectors, which of its
 * bits count them, which can be written, where the table and the pending
 * bits are, what each writable bit does to a message aimed at a RAM word;
 * which frame offset raises an SPI, which SPIs it takes, and which
 * readable frame bits say so. */
#define MX_GICD_EN 0x100
#define MX_GICD_CLRPEND 0x280
#define MX_GICD_CFG 0xc00

static void clear_spi(uint32_t id) { mmio_write32(gicd + MX_GICD_CLRPEND + 4 * (id / 32), 1u << (id % 32)); }

static unsigned cap_ids(uint32_t bdf, uint8_t *ids, uint32_t *at) {
    unsigned n = 0;
    for (uint32_t p = pci_cap_next_k(bdf, 0, &ids[0]); p && n < 16; p = pci_cap_next_k(bdf, p, &ids[n])) at[n++] = p;
    return n;
}

/* The bits of the capability's first dword as `v`, then one request on
 * queue 0 with vector 0; *mem is what the message wrote (0: nothing). */
static int msg_with(struct vdev *v, uintptr_t notify0, const struct virtio_pci_layout *l, uint32_t bdf, uint32_t cap,
                    uint32_t ctl, volatile uint32_t *mem) {
    pci_cfg_write(bdf, cap, ctl);
    v->notify = notify0;
    *mem = 0;
    queue_vec = 0;
    up(v, l);
    int r = request(v);
    queue_vec = 0xffff;
    __asm__ volatile("dsb sy" ::: "memory");
    return r;
}

static void observe_frame(uintptr_t fr, uint32_t *raise, uint32_t *lo, uint32_t *hi) {
    uint32_t before[32], now[32];
    *raise = ~0u;
    *lo = *hi = 0;
    /* Every SPI nobody uses: edge (messages are edges, BSA E.4), not pending. */
    for (uint32_t id = 32; id < 1020; id++) {
        if (mmio_read32(gicd + MX_GICD_EN + 4 * (id / 32)) >> (id % 32) & 1) continue;
        uintptr_t c = gicd + MX_GICD_CFG + 4 * (id / 16);
        mmio_write32(c, mmio_read32(c) | 2u << 2 * (id % 16));
        clear_spi(id);
    }
    for (uint32_t off = 0; off < 0x1000; off += 4) {
        uint32_t x = mmio_read32(fr + off);
        if (x) kprintf("c2o: msix-observe: frame +0x%03x reads 0x%08x\n", off, x);
    }
    /* One offset at a time: does writing any SPI number raise that SPI? */
    for (uint32_t off = 0; off < 0x1000; off += 4) {
        uint32_t first = 0, last = 0, count = 0;
        for (uint32_t id = 32; id < 1020; id++) {
            pending_spis(before);
            mmio_write32(fr + off, id);
            pending_spis(now);
            uint32_t got = new_spi(before, now);
            if (got == id) { if (!count++) first = id; last = id; }
            for (uint32_t k = 32; got && k < 1020; k++)        /* whatever it raised */
                if ((now[k / 32] & ~before[k / 32]) >> (k % 32) & 1) clear_spi(k);
            if (!count && id == 32 + 255) break;           /* nothing in the first 256: not this one */
        }
        if (!count) continue;
        kprintf("c2o: msix-observe: frame +0x%03x raises the SPI written to it: %u-%u, %u of them\n", off, first,
                last, count);
        if (*raise == ~0u) { *raise = off; *lo = first; *hi = last; }
    }
    if (*raise == ~0u) return;
    /* The readable bits that hold the first SPI and how many there are. */
    uint32_t n = *hi - *lo + 1;
    for (uint32_t off = 0; off < 0x1000; off += 4) {
        uint32_t x = mmio_read32(fr + off);
        for (unsigned a = 0; x && a < 32; a++)
            for (unsigned b = 0; b < 32; b++)
                if ((x >> a & 0x3ff) == *lo && (x >> b & 0x3ff) == n && x == (*lo << a | n << b))
                    kprintf("c2o: msix-observe: frame +0x%03x = first SPI << %u | count << %u\n", off, a, b);
    }
}

static void observe_msix(const struct fdt *f) {
    int gic = fdt_find_compatible(f, "arm,gic-v3", -1), v2m = fdt_find_compatible(f, "arm,gic-v2m-frame", -1);
    uint64_t base, size, fbase, fsize;
    if (gic < 0 || v2m < 0 || fdt_reg(f, gic, 0, &base, &size) || fdt_reg(f, v2m, 0, &fbase, &fsize)) {
        kprintf("c2o: msix-observe: no GICv3 or v2m frame\n");
        return;
    }
    gicd = ioremap(base, 0x10000);
    uintptr_t fr = ioremap(fbase, 0x1000);
    if (!qp && !(qp = kmalloc(sizeof *qp))) return;
    const struct pci_func *fn[5] = { 0 };
    for (int i = 0; i < pci_count(); i++) {
        const struct pci_func *p = pci_get(i);
        if (PCI_BUS(p->bdf) == 0 && PCI_DEV(p->bdf) >= 2 && PCI_DEV(p->bdf) <= 4) fn[PCI_DEV(p->bdf)] = p;
    }
    if (!fr || !fn[2] || !fn[3] || !fn[4]) {
        kprintf("c2o: msix-observe: not the machine this test needs\n");
        return;
    }
    kprintf("c2o: msix-observe: frame at 0x%lx, %lu bytes\n", (unsigned long)fbase, (unsigned long)fsize);

    /* Which capability comes with vectors. */
    uint8_t ids[5][17];
    uint32_t at[5][16];
    unsigned n[5];
    for (int d = 2; d <= 4; d++) {
        n[d] = cap_ids(fn[d]->bdf, ids[d], at[d]);
        for (unsigned k = 0; k < n[d]; k++)
            if (ids[d][k] != VIRTIO_PCI_CAP_ID)
                kprintf("c2o: msix-observe: 00:%02x.0 capability 0x%02x at 0x%02x: %08x %08x %08x\n", d, ids[d][k],
                        at[d][k], pci_cfg_read(fn[d]->bdf, at[d][k]), pci_cfg_read(fn[d]->bdf, at[d][k] + 4),
                        pci_cfg_read(fn[d]->bdf, at[d][k] + 8));
    }
    uint32_t c2 = 0, c4 = 0;
    unsigned id = 0, many = 0;
    for (unsigned k = 0; k < n[2]; k++) {
        int in3 = 0;
        uint32_t in4 = 0;
        for (unsigned j = 0; j < n[3]; j++) in3 |= ids[3][j] == ids[2][k];
        for (unsigned j = 0; j < n[4]; j++) if (ids[4][j] == ids[2][k]) in4 = at[4][j];
        if (!in3 && in4) { id = ids[2][k]; c2 = at[2][k]; c4 = in4; many++; }
    }
    kprintf("c2o: msix-observe: capability 0x%02x comes with vectors (%u such)\n", id, many);
    if (many != 1) return;
    /* The same capability on other devices, tables in other BARs: dword +4's
     * low 3 bits as the BAR, the rest as the offset, find a masked entry
     * that keeps an address. */
    for (int i = 0; i < pci_count(); i++) {
        const struct pci_func *o = pci_get(i);
        uint8_t oid = 0;
        uint32_t p = 0;
        if (PCI_DEV(o->bdf) <= 4 || !o->decode) continue;
        do p = pci_cap_next_k(o->bdf, p, &oid); while (p && oid != id);
        if (!p) continue;
        uint32_t w = pci_cfg_read(o->bdf, p + 4), b = w & 7;
        uintptr_t e = b < 6 ? pci_bar_map(o, (int)b) : 0;
        if (!e) continue;
        e += w & ~7u;
        uint32_t ctl = mmio_read32(e + 12);
        mmio_write32(e, 0x5a5a5a58u);
        int kept = mmio_read32(e) == 0x5a5a5a58u;
        mmio_write32(e, 0);
        kprintf("c2o: msix-observe: %04x:%04x dword +4 0x%08x: BAR%u +0x%x, entry 0 %s\n", o->vendor, o->device, w, b,
                w & ~7u, (ctl & 1) && kept ? "masked and writable" : "not there");
    }
    uint32_t bdf = fn[2]->bdf, d0 = pci_cfg_read(bdf, c2), e0 = pci_cfg_read(fn[4]->bdf, c4);
    kprintf("c2o: msix-observe: upper half with 3 vectors 0x%04x, with more 0x%04x\n", d0 >> 16, e0 >> 16);
    pci_cfg_write(bdf, c2, 0xffffffffu);
    uint32_t ones = pci_cfg_read(bdf, c2);
    pci_cfg_write(bdf, c2, 0);
    uint32_t zeros = pci_cfg_read(bdf, c2);
    uint32_t wbits = ones ^ zeros;
    kprintf("c2o: msix-observe: writable bits of its first dword 0x%08x\n", wbits);

    /* Dwords +4 and +8 each name a BAR and an offset; which BAR bits, and
     * which of the two is the table: 3 entries whose vector control reads
     * masked, whose address and data can be written. */
    struct virtio_pci_layout l;
    if (virtio_pci_find(pci_kcfg(), fn[2], &l) != 0) return;
    uintptr_t bars[6] = { 0 };
    for (int b = 0; b < 6; b++)
        if (fn[2]->bar[b].placed) bars[b] = pci_bar_map(fn[2], b);
    uintptr_t loc[2] = { 0, 0 };
    int table = -1;
    for (int k = 0; k < 2; k++) {
        uint32_t w = pci_cfg_read(bdf, c2 + 4 + 4 * k), b = w & 7, off = w & ~7u;
        if (b > 5 || !bars[b] || off + 48 > fn[2]->bar[b].size) {
            kprintf("c2o: msix-observe: dword +%d 0x%08x: no such BAR\n", 4 + 4 * k, w);
            continue;
        }
        loc[k] = bars[b] + off;
        uint32_t good = 0;
        for (unsigned e = 0; e < 3; e++) {
            uintptr_t t = loc[k] + 16 * e;
            uint32_t ctl = mmio_read32(t + 12);
            mmio_write32(t, 0x5a5a5a58u);
            mmio_write32(t + 8, 0xa5a5a5a5u);
            good += ctl == 1 && mmio_read32(t) == 0x5a5a5a58u && mmio_read32(t + 8) == 0xa5a5a5a5u;
            mmio_write32(t, 0);
            mmio_write32(t + 8, 0);
        }
        kprintf("c2o: msix-observe: dword +%d 0x%08x: BAR%u +0x%x, %u of 3 entries masked and writable\n", 4 + 4 * k,
                w, b, off, good);
        if (good == 3) table = k;
    }
    if (table < 0 || !loc[1 - table]) return;
    uintptr_t t = loc[table], pba = loc[1 - table];

    struct vdev v = { bars[l.common.bar] + l.common.off, bars[l.isr.bar] + l.isr.off,
                      bars[l.notify.bar] + l.notify.off, pmm_alloc(1), 0 };
    uint64_t page = pmm_alloc(0);
    if (!v.page || !page) return;
    uintptr_t notify0 = v.notify;
    volatile uint32_t *mem = (volatile uint32_t *)phys_to_virt(page);
    set_cmd(bdf, 4, 0x400);
    mmio_write32(t, (uint32_t)page);
    mmio_write32(t + 4, (uint32_t)(page >> 32));
    mmio_write32(t + 8, 0xc20c0de);
    mmio_write32(t + 12, 0);
    uint32_t enable = 0;
    int r = msg_with(&v, notify0, &l, bdf, c2, 0, mem);
    kprintf("c2o: msix-observe: no bit on: request %d, message 0x%08x\n", r, *mem);
    for (unsigned b = 0; b < 32; b++) {
        if (!(wbits >> b & 1)) continue;
        r = msg_with(&v, notify0, &l, bdf, c2, 1u << b, mem);
        kprintf("c2o: msix-observe: bit %u alone: request %d, message 0x%08x, ISR 0x%02x\n", b, r, *mem,
                mmio_read8(v.isr));
        if (*mem == 0xc20c0de) enable |= 1u << b;
    }
    kprintf("c2o: msix-observe: enable = bits 0x%08x of the first dword\n", enable);
    if (!enable) return;
    for (unsigned b = 0; b < 32; b++) {
        if (!((wbits & ~enable) >> b & 1)) continue;
        r = msg_with(&v, notify0, &l, bdf, c2, enable | 1u << b, mem);
        uint32_t held = *mem, pend = mmio_read32(pba);
        pci_cfg_write(bdf, c2, enable);
        (void)pci_cfg_read(bdf, c2);
        kprintf("c2o: msix-observe: enable and bit %u: request %d, message 0x%08x, pending bits 0x%x; bit %u off "
                "again: message 0x%08x, pending bits 0x%x\n", b, r, held, pend, b, *mem, mmio_read32(pba));
    }
    mmio_write32(t + 12, 1);
    r = msg_with(&v, notify0, &l, bdf, c2, enable, mem);
    uint32_t held = *mem, pend = mmio_read32(pba);
    mmio_write32(t + 12, 0);
    kprintf("c2o: msix-observe: entry 0 masked: request %d, message 0x%08x, pending bits 0x%x; unmasked: message "
            "0x%08x, pending bits 0x%x\n", r, held, pend, *mem, mmio_read32(pba));
    /* Vectors past the table are refused (virtio 1.3 4.1.5.1.2). */
    mmio_write16(v.common + VPC_MSIX_CONFIG, 2);
    unsigned a2 = mmio_read16(v.common + VPC_MSIX_CONFIG);
    mmio_write16(v.common + VPC_MSIX_CONFIG, 3);
    unsigned a3 = mmio_read16(v.common + VPC_MSIX_CONFIG);
    kprintf("c2o: msix-observe: config vector 2 reads back 0x%04x, vector 3 of 3 0x%04x\n", a2, a3);

    /* The frame, then a device's message through it. */
    uint32_t raise, lo, hi, before[32], now[32];
    observe_frame(fr, &raise, &lo, &hi);
    if (raise != ~0u) {
        uint64_t to = fbase + raise;
        mmio_write32(t, (uint32_t)to);
        mmio_write32(t + 4, (uint32_t)(to >> 32));
        mmio_write32(t + 8, hi);
        pending_spis(before);
        r = msg_with(&v, notify0, &l, bdf, c2, enable, mem);
        pending_spis(now);
        uint32_t got = new_spi(before, now);
        kprintf("c2o: msix-observe: entry 0 aimed at the frame with %u: request %d, pending SPI %u\n", hi, r, got);
        if (got && got != ~0u) clear_spi(got);
    }
    /* Back as found. */
    mmio_write8(v.common + VPC_STATUS, 0);
    for (int k = 0; k < 1000 && mmio_read8(v.common + VPC_STATUS); k++) {}
    mmio_write32(t + 12, 1);
    pci_cfg_write(bdf, c2, 0);
    set_cmd(bdf, 0x400, 4);                                 /* INTx off again, as pci_program left it */
    pmm_free(v.page, 1);
    pmm_free(page, 0);
    kprintf("c2o: msix-observe: done\n");
}

/* virtio-pci (P3): every virtio device on PCI after the drivers started:
 * its line and whether it took interrupts with a cause of its own (on a
 * shared line each device checks its ISR, so a count above 0 means its
 * own interrupts arrived). */
static void list_virtio_pci(void) {
    static const uint32_t types[] = { 1, 2, 4, 9, 16, 18 };
    int n = 0;
    for (unsigned t = 0; t < sizeof types / sizeof types[0]; t++)
        for (int k = 0;; k++) {
            struct virtio_dev *d = virtio_find(types[t], k);
            if (!d) break;
            if (!d->pci) continue;
            const struct pci_func *fn = pci_get(d->pci - 1);
            kprintf("c2o: test: virtio-pci: %02x:%02x.%u type %u #%d: %s, irq %u, interrupts %s, vectors %u\n",
                    PCI_BUS(fn->bdf), PCI_DEV(fn->bdf), PCI_FN(fn->bdf), types[t], d->index,
                    d->claimed ? "started" : "not started", d->intid, d->interrupts ? "yes" : "none", d->vectors);
            n++;
        }
    kprintf("c2o: test: virtio-pci: %d device%s\n", n, n == 1 ? "" : "s");
}

void ktest_pci(const struct fdt *f, const char *name) {
    if (!strcmp(name, "pci-observe")) observe(f);
    if (!strcmp(name, "bridge-observe")) observe_bridge(f);
    if (!strcmp(name, "pci-enum")) enumerate();
    if (!strcmp(name, "intx-observe")) observe_intx(f);
    if (!strcmp(name, "msix-observe")) observe_msix(f);
    if (!strcmp(name, "virtio-pci")) list_virtio_pci();
}
