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
#include "ktest.h"
#include "mmio.h"
#include "pci.h"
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

void ktest_pci(const struct fdt *f, const char *name) {
    if (!strcmp(name, "pci-observe")) observe(f);
    if (!strcmp(name, "pci-enum")) enumerate();
}
