// The PCI host bridge (G-utm part 1, decision 028): a generic ECAM bridge
// from the device tree ("pci-host-ecam-generic", ECAM formula from Arm
// BSA 1.0C), its windows, bus 0 enumerated, BARs placed by us (nobody runs
// firmware before C2O with -kernel or UTM's kernel drive) and memory
// decoding turned on. Bridges (P2), interrupts (P3, P4) come later. Every
// configuration access is a plain 32-bit LDR/STR (mmio.h, for HVF). Our own
// code.
#include "pci.h"
#include "kernel.h"
extern "C" {
#include "kfmt.h"
#include "kmutex.h"
}
#include "mmio.h"
#include "vm.h"

namespace {

// Rank 33 by rule (decision 028: kmutexes carry no lockrank): taken only at
// boot and probe, nothing at rank 33 or below held, may allocate inside.
kmutex pci_lock = KMUTEX_INIT("pci");

uintptr_t ecam_va;          // bus `bus_first` only (1 MiB)
uint32_t bus_first;
pci_func funcs[PCI_MAX_FUNCS];
int nfuncs;

uintptr_t cfg_addr(uint32_t bdf, uint32_t off) {
    return ecam_va + (static_cast<uintptr_t>(bdf & 0xff) << 12) + (off & 0xffcu);
}

uint32_t ecam_read(void *, uint32_t bdf, uint32_t off) {
    if (!ecam_va || PCI_BUS(bdf) != bus_first) return 0xffffffffu;
    return mmio_read32(cfg_addr(bdf, off));
}

void ecam_write(void *, uint32_t bdf, uint32_t off, uint32_t v) {
    if (!ecam_va || PCI_BUS(bdf) != bus_first) return;
    mmio_write32(cfg_addr(bdf, off), v);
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
        (nw = fdt_pci_windows(f, host, w, 4)) < 0 || size < (1u << 20)) {
        kprintf("c2o: pci: host bridge with a damaged device tree node: not used\n");
        return;
    }
    uint64_t buses = size >> 20;
    if (last - first + 1 > buses) last = first + static_cast<uint32_t>(buses) - 1;
    kmutex_lock(&pci_lock);
    bus_first = first;
    ecam_va = ioremap(base, 1u << 20);
    if (!ecam_va) {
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
    nfuncs = pci_scan_bus(&ecam, first, funcs, PCI_MAX_FUNCS);
    for (int i = 0; i < nfuncs; i++) pci_size_bars(&ecam, &funcs[i]);
    pci_alloc alloc;
    pci_alloc_init(&alloc, w, nw);
    pci_assign(&alloc, funcs, nfuncs);
    int decoding = 0;
    for (int i = 0; i < nfuncs; i++) {
        decoding += pci_program(&ecam, &funcs[i]);
        log_func(funcs[i]);
    }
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

extern "C" uint32_t pci_cap_next_k(uint32_t bdf, uint32_t at, uint8_t *id) { return pci_cap_next(&ecam, bdf, at, id); }
