// PCI, pure parts (G-utm part 1, decision 028): enumeration, BAR sizing and
// placement, capability lists. Built into the kernel and into
// tests/host/test_pci.c. Sources in pci.h. Our own code.
#include "pci.h"

namespace {

inline uint32_t rd(const pci_cfg *c, uint32_t bdf, uint32_t off) { return c->read(c->ctx, bdf, off); }
inline void wr(const pci_cfg *c, uint32_t bdf, uint32_t off, uint32_t v) { c->write(c->ctx, bdf, off, v); }
inline uint8_t rd8(const pci_cfg *c, uint32_t bdf, uint32_t off) {
    return static_cast<uint8_t>(rd(c, bdf, off & ~3u) >> (8 * (off & 3)));
}

bool pow2(uint64_t v) { return v && !(v & (v - 1)); }

// One function's identity; false if absent (vendor 0xffff).
bool read_func(const pci_cfg *c, uint32_t bdf, pci_func *f) {
    uint32_t id = rd(c, bdf, PCI_ID);
    if ((id & 0xffff) == 0xffff) return false;
    *f = {};
    f->bdf = bdf;
    f->vendor = static_cast<uint16_t>(id);
    f->device = static_cast<uint16_t>(id >> 16);
    f->class_rev = rd(c, bdf, PCI_CLASS_REV);
    f->hdr_type = static_cast<uint8_t>(PCI_HDR_TYPE(rd8(c, bdf, PCI_HDR_DWORD + 2)));
    f->pin = rd8(c, bdf, PCI_INT_DWORD + 1);
    if (f->pin > 4) f->pin = 0;
    return true;
}

// Where a BAR may go: the window's space, prefetchability and bus range.
bool fits_kind(const fdt_pci_window &w, const pci_bar &b, bool want64window) {
    if (w.prefetch && !b.prefetch) return false;
    if (b.kind == PCI_BAR_MEM32) return w.space == FDT_PCI_MEM32;
    return want64window ? w.space == FDT_PCI_MEM64 : w.space == FDT_PCI_MEM32;
}

// Try to put b in window i; true on success.
bool place_in(pci_alloc *a, int i, pci_bar *b) {
    const fdt_pci_window &w = a->w[i];
    uint64_t start = (a->next[i] + b->size - 1) & ~(b->size - 1);
    if (start < a->next[i]) return false;                     // wrapped
    uint64_t end = start + b->size;                            // exclusive
    if (end < start || end - w.pci > w.size) return false;
    if (b->kind == PCI_BAR_MEM32 && end > 0x100000000ull) return false;
    b->pci = start;
    b->cpu = w.cpu + (start - w.pci);
    b->placed = 1;
    a->next[i] = end;
    return true;
}

}  // namespace

extern "C" int pci_scan_bus(const struct pci_cfg *c, uint32_t bus, struct pci_func *out, int max) {
    int n = 0;
    for (uint32_t d = 0; d < 32 && n < max; d++) {
        pci_func f0;
        if (!read_func(c, PCI_BDF(bus, d, 0), &f0)) continue;
        out[n++] = f0;
        if (!(rd8(c, PCI_BDF(bus, d, 0), PCI_HDR_DWORD + 2) & PCI_HDR_MULTI)) continue;
        for (uint32_t fn = 1; fn < 8 && n < max; fn++) {
            pci_func f;
            if (read_func(c, PCI_BDF(bus, d, fn), &f)) out[n++] = f;
        }
    }
    return n;
}

extern "C" int pci_size_bars(const struct pci_cfg *c, struct pci_func *f) {
    for (int i = 0; i < 6; i++) f->bar[i] = {};
    if (f->hdr_type != 0) return 0;
    uint32_t bdf = f->bdf;
    uint32_t cmd = rd(c, bdf, PCI_CMD_STATUS) & 0xffff;
    uint32_t off = cmd & ~(PCI_CMD_MEMORY | PCI_CMD_IO);
    wr(c, bdf, PCI_CMD_STATUS, off);                           // decoding off, and it stays off: pci_program decides
    int bad = 0;
    for (int i = 0; i < 6; i++) {
        uint32_t reg = PCI_BAR0 + 4 * static_cast<uint32_t>(i);
        uint32_t old = rd(c, bdf, reg);
        wr(c, bdf, reg, 0xffffffffu);
        uint32_t mask = rd(c, bdf, reg);
        wr(c, bdf, reg, old);
        pci_bar &b = f->bar[i];
        if (old & 1) {                                         // I/O space (IEEE 1275)
            uint32_t m = mask & ~3u;
            if (!m) continue;
            if (!(m >> 16)) m |= 0xffff0000u;                  // decodes 16 bits only
            uint32_t size = ~m + 1;
            b.kind = PCI_BAR_IO;                               // never used, so never BAD
            b.size = pow2(size) ? size : 0;
            continue;
        }
        uint32_t type = old >> 1 & 3;                          // 00 = 32-bit, 10 = 64-bit
        b.prefetch = old >> 3 & 1;
        uint64_t m = mask & ~0xfu;
        if (type == 2) {
            if (i == 5) { b.kind = PCI_BAR_BAD; bad = 1; continue; }
            uint32_t hreg = reg + 4, hold = rd(c, bdf, hreg);
            wr(c, bdf, hreg, 0xffffffffu);
            uint32_t hmask = rd(c, bdf, hreg);
            wr(c, bdf, hreg, hold);
            m |= static_cast<uint64_t>(hmask) << 32;
            i++;                                               // the upper half is not a BAR
            if (!(m & 0xfffffffffffffff0ull)) { b.prefetch = 0; continue; }
            uint64_t size = ~m + 1;
            if (!pow2(size)) { b.kind = PCI_BAR_BAD; bad = 1; continue; }   // pow2: the mask is contiguous
            b.kind = PCI_BAR_MEM64;
            b.size = size;
            continue;
        }
        if (type != 0) { b.kind = PCI_BAR_BAD; bad = 1; continue; }   // 01, 11: reserved
        if (!m) { b.prefetch = 0; continue; }
        uint64_t size = (~m + 1) & 0xffffffffull;
        if (!pow2(size)) { b.kind = PCI_BAR_BAD; bad = 1; continue; }
        b.kind = PCI_BAR_MEM32;
        b.size = size;
    }
    (void)off;
    return bad ? -1 : 0;
}

extern "C" void pci_alloc_init(struct pci_alloc *a, const struct fdt_pci_window *w, int n) {
    a->n = 0;
    for (int i = 0; i < n && a->n < 4; i++) {
        a->w[a->n] = w[i];
        a->next[a->n] = w[i].pci;
        a->n++;
    }
}

extern "C" int pci_assign(struct pci_alloc *a, struct pci_func *fs, int n) {
    // Every memory BAR, largest first (a simple selection: at most
    // 6 * PCI_MAX_FUNCS BARs, once at boot).
    pci_bar *list[6 * PCI_MAX_FUNCS];
    int k = 0;
    for (int i = 0; i < n && i < PCI_MAX_FUNCS; i++)
        for (int b = 0; b < 6; b++) {
            pci_bar *bar = &fs[i].bar[b];
            bar->placed = 0;
            if (bar->kind == PCI_BAR_MEM32 || bar->kind == PCI_BAR_MEM64) list[k++] = bar;
        }
    for (int i = 0; i < k; i++) {                              // stable: equal sizes keep their order
        int big = i;
        for (int j = i + 1; j < k; j++)
            if (list[j]->size > list[big]->size) big = j;
        pci_bar *t = list[big];
        for (int j = big; j > i; j--) list[j] = list[j - 1];
        list[i] = t;
    }
    int missed = 0;
    for (int i = 0; i < k; i++) {
        pci_bar *b = list[i];
        bool done = false;
        for (int pass = 0; pass < 2 && !done; pass++) {
            bool want64 = b->kind == PCI_BAR_MEM64 && pass == 0;
            if (b->kind == PCI_BAR_MEM32 && pass == 1) break;
            for (int w = 0; w < a->n && !done; w++)
                if (fits_kind(a->w[w], *b, want64)) done = place_in(a, w, b);
        }
        if (!done) missed++;
    }
    return missed;
}

extern "C" int pci_program(const struct pci_cfg *c, struct pci_func *f) {
    f->decode = 0;
    uint32_t bdf = f->bdf;
    // Whatever happens below, I/O decoding (never placed) and memory
    // decoding start off: a BAR left at a stale address must not answer.
    uint32_t cmd = rd(c, bdf, PCI_CMD_STATUS) & 0xffff & ~(PCI_CMD_MEMORY | PCI_CMD_IO);
    wr(c, bdf, PCI_CMD_STATUS, cmd);
    if (f->hdr_type != 0) return 0;                            // bridges: P2
    for (int i = 0; i < 6; i++) {
        const pci_bar &b = f->bar[i];
        if (b.kind == PCI_BAR_BAD) return 0;
        if ((b.kind == PCI_BAR_MEM32 || b.kind == PCI_BAR_MEM64) && !b.placed) return 0;
    }
    for (int i = 0; i < 6; i++) {
        const pci_bar &b = f->bar[i];
        uint32_t reg = PCI_BAR0 + 4 * static_cast<uint32_t>(i);
        if (b.kind == PCI_BAR_MEM32) wr(c, bdf, reg, static_cast<uint32_t>(b.pci));
        if (b.kind == PCI_BAR_MEM64) {
            wr(c, bdf, reg, static_cast<uint32_t>(b.pci));
            wr(c, bdf, reg + 4, static_cast<uint32_t>(b.pci >> 32));
        }
    }
    wr(c, bdf, PCI_CMD_STATUS, cmd | PCI_CMD_MEMORY);
    f->decode = 1;
    return 1;
}

extern "C" uint32_t pci_cap_next(const struct pci_cfg *c, uint32_t bdf, uint32_t at, uint8_t *id) {
    if ((rd(c, bdf, PCI_ID) & 0xffff) == 0xffff) return 0;
    if (!(rd(c, bdf, PCI_CMD_STATUS) >> 16 & PCI_STATUS_CAPS)) return 0;
    // Walk from the start every time and end the list at the first pointer
    // seen twice, so a looping list is finite for a caller that chains
    // calls: offsets 0x40-0xfc are 48 dwords, one bit each.
    uint64_t seen = 0;
    bool after = at == 0;
    for (uint32_t p = rd8(c, bdf, PCI_CAP_PTR);;) {
        if (p < 0x40 || p > 0xfc || (p & 3)) return 0;
        uint64_t bit = 1ull << ((p - 0x40) / 4);
        if (seen & bit) return 0;
        seen |= bit;
        uint32_t hdr = rd(c, bdf, p);
        if (after) {
            *id = static_cast<uint8_t>(hdr);
            return p;
        }
        if (p == at) after = true;
        p = hdr >> 8 & 0xff;
    }
}
