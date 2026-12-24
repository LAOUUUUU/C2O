// The PCI host bridge (G-utm part 1, decision 028): a generic ECAM bridge
// from the device tree ("pci-host-ecam-generic", ECAM formula from Arm
// BSA 1.0C), its windows, every bus enumerated through bridges (P2), BARs
// and bridge windows placed by us (nobody runs firmware before C2O with
// -kernel or UTM's kernel drive) and memory decoding turned on. P3: bus
// mastering and shared INTx lines. P4: MSI-X vectors (gicv2m.cpp). Every
// configuration access is a plain 32-bit LDR/STR (mmio.h, for HVF). Our own
// code.
#include "pci.h"
#include "kernel.h"
extern "C" {
#include "kfmt.h"
#include "kmalloc.h"
#include "kmutex.h"
}
#include "irq.h"
#include "mmio.h"
#include "msi.h"
#include "vm.h"

namespace {

// Rank 33 by rule (decision 028: kmutexes carry no lockrank): taken only at
// boot and probe, nothing at rank 33 or below held, may allocate inside.
kmutex pci_lock = KMUTEX_INIT("pci");

// ECAM, one 1 MiB mapping per bus, made when a bus is first reached. The
// `reg` base is bus `bus_first` (the bridge's first bus), not bus 0.
uint64_t ecam_pa;
uint32_t bus_first, bus_last;
uintptr_t bus_va[256];
bool ecam_fixed;            // after pci_init: no new mappings (the walk made them under pci_lock)
pci_func *funcs;            // on the heap, as many as were found (small-ram has 10 MiB)
int nfuncs;
const fdt *pci_fdt;         // the boot tree (static in main.c) and the host node, for interrupt-map
int pci_host = -1;

// Shared INTx lines (P3). Entries are only added, under pci_lock (thread
// context); the dispatcher reads them without a lock: an entry is written
// before the count that covers it is published (release / acquire).
struct intx_line {
    uint32_t intid;
    int n;
    int edge;
    struct { irq_handler h; void *ctx; } e[PCI_MAX_FUNCS];
};
constexpr int INTX_LINES = 8;
intx_line *lines;           // on the heap at the first registration (small-ram)

void intx_dispatch(void *ctx) {
    intx_line *l = static_cast<intx_line *>(ctx);
    int n = __atomic_load_n(&l->n, __ATOMIC_ACQUIRE);
    for (int k = 0; k < n; k++) l->e[k].h(l->e[k].ctx);
}

// The configuration address of bdf/off, or 0 off the bridge's buses.
uintptr_t cfg_addr(uint32_t bdf, uint32_t off) {
    uint32_t bus = PCI_BUS(bdf);
    if (!ecam_pa || bus < bus_first || bus > bus_last) return 0;
    if (!bus_va[bus] && !ecam_fixed)
        bus_va[bus] = ioremap(ecam_pa + (static_cast<uint64_t>(bus - bus_first) << 20), 1u << 20);
    if (!bus_va[bus]) return 0;
    return bus_va[bus] + (static_cast<uintptr_t>(bdf & 0xff) << 12) + (off & 0xffcu);
}

uint32_t ecam_read(void *, uint32_t bdf, uint32_t off) {
    uintptr_t a = cfg_addr(bdf, off);
    return a ? mmio_read32(a) : 0xffffffffu;
}

void ecam_write(void *, uint32_t bdf, uint32_t off, uint32_t v) {
    uintptr_t a = cfg_addr(bdf, off);
    if (a) mmio_write32(a, v);
}

const pci_cfg ecam = { ecam_read, ecam_write, nullptr };

// "16 KiB", "752 MiB", "512 GiB", or bytes in hex when not a whole unit.
void size_text(uint64_t v, char *out) {
    static const char *const units[] = { "bytes", "KiB", "MiB", "GiB", "TiB" };
    int u = 0;
    while (u < 4 && v >= 1024 && v % 1024 == 0) { v /= 1024; u++; }
    ksnprintf(out, 32, "%lu %s", static_cast<unsigned long>(v), units[u]);
}

const char *space_name(uint32_t s) {
    return s == FDT_PCI_IO ? "I/O" : s == FDT_PCI_MEM32 ? "32-bit" : "64-bit";
}

void log_func(const pci_func &f) {
    static const char pins[] = "-ABCD";
    kprintf("c2o: pci: %02x:%02x.%u %04x:%04x class %06x pin %c\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf),
            f.vendor, f.device, f.class_rev >> 8, pins[f.pin]);
    for (int i = 0; i < 6; i++) {
        const pci_bar &b = f.bar[i];
        if (b.kind == PCI_BAR_NONE) continue;
        char sz[32];
        size_text(b.size, sz);
        const char *pf = b.prefetch ? " prefetchable" : "";
        if (b.kind == PCI_BAR_BAD)
            kprintf("c2o: pci: %02x:%02x.%u BAR%d: not a valid BAR, decoding off\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf),
                    PCI_FN(f.bdf), i);
        else if (b.kind == PCI_BAR_IO)
            kprintf("c2o: pci: %02x:%02x.%u BAR%d I/O %s: not used\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf),
                    i, sz);
        else if (b.placed)
            kprintf("c2o: pci: %02x:%02x.%u BAR%d %s%s %s at 0x%lx\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf), i,
                    b.kind == PCI_BAR_MEM64 ? "64-bit" : "32-bit", pf, sz, static_cast<unsigned long>(b.cpu));
        else
            kprintf("c2o: pci: %02x:%02x.%u BAR%d %s%s %s: no room, decoding off\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf),
                    PCI_FN(f.bdf), i, b.kind == PCI_BAR_MEM64 ? "64-bit" : "32-bit", pf, sz);
    }
    if (f.hdr_type != 1) return;
    if (!f.sec) {
        kprintf("c2o: pci: %02x:%02x.%u bridge: no bus number, nothing behind it scanned\n", PCI_BUS(f.bdf),
                PCI_DEV(f.bdf), PCI_FN(f.bdf));
        return;
    }
    kprintf("c2o: pci: %02x:%02x.%u bridge to buses %u-%u%s\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf), f.sec,
            f.sub, f.blocked || !f.decode ? ", off" : "");
    for (int g = 0; g < 2; g++) {
        const pci_bar &w = f.win[g];
        if (w.kind == PCI_BAR_NONE) continue;
        char sz[32];
        size_text(w.size, sz);
        const char *what = g ? (w.kind == PCI_BAR_MEM64 ? "prefetchable 64-bit" : "prefetchable 32-bit") : "32-bit";
        if (w.kind == PCI_BAR_BAD)
            kprintf("c2o: pci: %02x:%02x.%u window %s: too big\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf),
                    g ? "prefetchable" : "32-bit");
        else if (!f.decode)
            kprintf("c2o: pci: %02x:%02x.%u window %s %s: off, the bridge is off\n", PCI_BUS(f.bdf),
                    PCI_DEV(f.bdf), PCI_FN(f.bdf), what, sz);
        else if (w.placed)
            kprintf("c2o: pci: %02x:%02x.%u window %s %s at 0x%lx\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf),
                    what, sz, static_cast<unsigned long>(w.cpu));
        else
            kprintf("c2o: pci: %02x:%02x.%u window %s %s: no room\n", PCI_BUS(f.bdf), PCI_DEV(f.bdf), PCI_FN(f.bdf),
                    what, sz);
    }
}

}  // namespace

extern "C" void pci_init(const struct fdt *f) {
    int host = fdt_find_compatible(f, "pci-host-ecam-generic", -1);
    if (host < 0) return;
    uint64_t base, size;
    uint32_t first, last;
    fdt_pci_window w[4];
    int nw;
    if (fdt_reg(f, host, 0, &base, &size) || fdt_pci_bus_range(f, host, &first, &last) ||
        (nw = fdt_pci_windows(f, host, w, 4)) < 0 || size < (1u << 20) || last < first || first > 255) {
        kprintf("c2o: pci: host bridge with a damaged device tree node: not used\n");
        return;
    }
    uint64_t buses = size >> 20;
    if (last > 255) last = 255;
    if (last - first + 1 > buses) last = first + static_cast<uint32_t>(buses) - 1;
    kmutex_lock(&pci_lock);
    pci_fdt = f;
    pci_host = host;
    ecam_pa = base;
    bus_first = first;
    bus_last = last;
    if (!cfg_addr(PCI_BDF(first, 0, 0), 0)) {
        ecam_pa = 0;
        kmutex_unlock(&pci_lock);
        kprintf("c2o: pci: can't map ECAM at 0x%lx\n", static_cast<unsigned long>(base));
        return;
    }
    kprintf("c2o: pci: host bridge: ECAM at 0x%lx, buses %u-%u\n", static_cast<unsigned long>(base), first, last);
    for (int i = 0; i < nw; i++) {
        char sz[32];
        size_text(w[i].size, sz);
        kprintf("c2o: pci: window %s%s 0x%lx, %s\n", space_name(w[i].space), w[i].prefetch ? " prefetchable" : "",
                static_cast<unsigned long>(w[i].cpu), sz);
    }
    // Walk into a scratch array of PCI_MAX_FUNCS, then keep only what was found.
    pci_func *scratch = static_cast<pci_func *>(kmalloc(sizeof(pci_func) * PCI_MAX_FUNCS));
    int found = scratch ? pci_enumerate(&ecam, first, last, scratch, PCI_MAX_FUNCS) : 0;
    funcs = found ? static_cast<pci_func *>(kmalloc(sizeof(pci_func) * static_cast<size_t>(found))) : nullptr;
    nfuncs = funcs ? found : 0;
    for (int i = 0; i < nfuncs; i++) funcs[i] = scratch[i];
    kfree(scratch);
    if (found && !funcs) kprintf("c2o: pci: out of memory for %d functions\n", found);
    for (int i = 0; i < nfuncs; i++) pci_size_bars(&ecam, &funcs[i]);
    pci_alloc alloc;
    pci_alloc_init(&alloc, w, nw);
    pci_assign(&alloc, funcs, nfuncs);
    int decoding = 0;
    for (int i = 0; i < nfuncs; i++) {
        decoding += pci_program(&ecam, &funcs[i]);
        log_func(funcs[i]);
    }
    msi_init(f, host);
    ecam_fixed = true;          // every bus with a function was scanned, so mapped, under the lock
    kmutex_unlock(&pci_lock);
    kprintf("c2o: pci: %d function%s, %d decoding\n", nfuncs, nfuncs == 1 ? "" : "s", decoding);
}

extern "C" int pci_count(void) { return nfuncs; }

extern "C" const struct pci_func *pci_get(int i) { return i >= 0 && i < nfuncs ? &funcs[i] : nullptr; }

extern "C" uint32_t pci_cfg_read(uint32_t bdf, uint32_t off) { return ecam_read(nullptr, bdf, off); }

extern "C" void pci_cfg_write(uint32_t bdf, uint32_t off, uint32_t v) { ecam_write(nullptr, bdf, off, v); }

extern "C" uintptr_t pci_bar_map(const struct pci_func *f, int bar) {
    if (!f || bar < 0 || bar > 5 || !f->decode) return 0;
    const pci_bar &b = f->bar[bar];
    if (!b.placed) return 0;
    return ioremap(b.cpu, b.size);
}

extern "C" const struct pci_cfg *pci_kcfg(void) { return &ecam; }

namespace {
void cmd_rmw(uint32_t bdf, uint32_t set, uint32_t clear) {
    // The Status half is written as 0: its bits are cleared by writing ones.
    uint32_t v = ecam_read(nullptr, bdf, PCI_CMD_STATUS) & 0xffffu;
    ecam_write(nullptr, bdf, PCI_CMD_STATUS, (v | set) & ~clear);
}
}  // namespace

extern "C" int pci_set_master(int i) {
    if (i < 0 || i >= nfuncs || !funcs[i].decode) return -1;
    kmutex_lock(&pci_lock);
    // `up` always points at an earlier bridge (pci_enumerate), so this ends.
    for (int j = i; j >= 0; j = funcs[j].up - 1) cmd_rmw(funcs[j].bdf, PCI_CMD_MASTER, 0);
    kmutex_unlock(&pci_lock);
    return 0;
}

extern "C" void pci_clear_master(int i) {
    if (i < 0 || i >= nfuncs) return;
    kmutex_lock(&pci_lock);
    cmd_rmw(funcs[i].bdf, PCI_CMD_INTX_OFF, PCI_CMD_MASTER);
    kmutex_unlock(&pci_lock);
}

extern "C" int pci_intx_register(int i, irq_handler h, void *ctx, uint32_t *intid) {
    int top;
    uint8_t pin;
    uint32_t id;
    int edge;
    if (!pci_fdt || pci_intx_route(funcs, nfuncs, i, &top, &pin) != 0 ||
        fdt_pci_intx(pci_fdt, pci_host, funcs[top].bdf << 8, pin, &id, &edge) != 0)
        return -1;
    kmutex_lock(&pci_lock);
    if (!lines) lines = static_cast<intx_line *>(kmalloc(sizeof(intx_line) * INTX_LINES));
    intx_line *l = nullptr;
    for (int k = 0; lines && k < INTX_LINES && !l; k++)
        if (lines[k].n && lines[k].intid == id) l = &lines[k];
    for (int k = 0; lines && k < INTX_LINES && !l; k++)
        if (!lines[k].n) l = &lines[k];
    int r = -1;
    if (l && l->n && (edge || l->edge)) l = nullptr;          // an edge can't be shared: one would be lost
    if (l && l->n < PCI_MAX_FUNCS) {
        l->e[l->n].h = h;
        l->e[l->n].ctx = ctx;
        if (l->n) {
            __atomic_store_n(&l->n, l->n + 1, __ATOMIC_RELEASE);
            r = 0;
        } else {
            l->intid = id;
            l->edge = edge;
            __atomic_store_n(&l->n, 1, __ATOMIC_RELEASE);
            r = irq_register(id, edge, intx_dispatch, l);
            if (r != 0) __atomic_store_n(&l->n, 0, __ATOMIC_RELEASE);
        }
    }
    if (r == 0) cmd_rmw(funcs[i].bdf, 0, PCI_CMD_INTX_OFF);
    kmutex_unlock(&pci_lock);
    if (r == 0) {
        *intid = id;
        kprintf("c2o: pci: %02x:%02x.%u INTx: pin %c at %02x:%02x.%u, irq %u (%s)\n", PCI_BUS(funcs[i].bdf),
                PCI_DEV(funcs[i].bdf), PCI_FN(funcs[i].bdf), "-ABCD"[pin], PCI_BUS(funcs[top].bdf),
                PCI_DEV(funcs[top].bdf), PCI_FN(funcs[top].bdf), id, edge ? "edge" : "level");
    }
    return r;
}

extern "C" uint32_t pci_msi_free(int i) {
    if (i < 0 || i >= nfuncs) return 0;
    kmutex_lock(&pci_lock);
    uint32_t n = msi_free(funcs[i].bdf);
    kmutex_unlock(&pci_lock);
    return n;
}

extern "C" int pci_msi_take(int i, uintptr_t table, uint32_t e, irq_handler h, void *ctx, uint32_t *spi) {
    if (i < 0 || i >= nfuncs || !table) return -1;
    uint64_t addr;
    uintptr_t t = table + e * MSIX_ENTRY_BYTES;
    mmio_write32(t + MSIX_CONTROL, MSIX_MASKED);
    kmutex_lock(&pci_lock);
    int r = msi_take(funcs[i].bdf, h, ctx, spi, &addr);
    kmutex_unlock(&pci_lock);
    if (r != 0) return -1;
    mmio_write32(t + MSIX_ADDR_LO, static_cast<uint32_t>(addr));
    mmio_write32(t + MSIX_ADDR_HI, static_cast<uint32_t>(addr >> 32));
    mmio_write32(t + MSIX_DATA, *spi);
    // A table that doesn't keep what is written would send nothing, or
    // something elsewhere.
    return mmio_read32(t + MSIX_ADDR_LO) == static_cast<uint32_t>(addr) &&
           mmio_read32(t + MSIX_ADDR_HI) == static_cast<uint32_t>(addr >> 32) && mmio_read32(t + MSIX_DATA) == *spi &&
           (mmio_read32(t + MSIX_CONTROL) & MSIX_MASKED) ? 0 : -1;
}

extern "C" uint32_t pci_cap_next_k(uint32_t bdf, uint32_t at, uint8_t *id) { return pci_cap_next(&ecam, bdf, at, id); }
