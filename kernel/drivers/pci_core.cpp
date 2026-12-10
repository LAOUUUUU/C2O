// PCI, pure parts (G-utm part 1, decision 028): enumeration through
// bridges, BAR sizing and placement, bridge windows, capability lists. Built into the kernel and into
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

bool is_mem(const pci_bar &b) { return b.kind == PCI_BAR_MEM32 || b.kind == PCI_BAR_MEM64; }
uint64_t align_of(const pci_bar &b) { return b.align ? b.align : b.size; }

// A bridge's bus number dword: primary, secondary, subordinate, and the
// fourth byte as it was.
void set_buses(const pci_cfg *c, uint32_t bdf, uint32_t pri, uint32_t sec, uint32_t sub) {
    uint32_t keep = rd(c, bdf, PCI_BR_BUSES) & 0xff000000u;
    wr(c, bdf, PCI_BR_BUSES, keep | (sub & 0xff) << 16 | (sec & 0xff) << 8 | (pri & 0xff));
}

struct walk_state {
    const pci_cfg *c;
    pci_func *out;
    int max, n;
    uint32_t next, last;
};

// Clear the bus numbers of every bridge on `bus`, stored in out or not
// (out may be full). True if one keeps numbers that claim a bus.
bool clear_bridges(const pci_cfg *c, uint32_t bus) {
    bool stuck = false;
    for (uint32_t d = 0; d < 32; d++) {
        uint32_t f0 = PCI_BDF(bus, d, 0);
        if ((rd(c, f0, PCI_ID) & 0xffff) == 0xffff) continue;
        uint32_t nfn = rd8(c, f0, PCI_HDR_DWORD + 2) & PCI_HDR_MULTI ? 8 : 1;
        for (uint32_t fn = 0; fn < nfn; fn++) {
            uint32_t bdf = PCI_BDF(bus, d, fn);
            if ((rd(c, bdf, PCI_ID) & 0xffff) == 0xffff) continue;
            if (PCI_HDR_TYPE(rd8(c, bdf, PCI_HDR_DWORD + 2)) != 1) continue;
            set_buses(c, bdf, bus, 0, 0);
            stuck |= (rd(c, bdf, PCI_BR_BUSES) & 0x00ffff00u) != 0;
        }
    }
    return stuck;
}

// Scan `bus` (its functions sit behind out[up - 1], or on the first bus),
// then number and walk each bridge found there. Depth is bounded: every
// level needs a bridge stored in out, and out holds at most max. A bridge
// stuck with numbers would clash with any numbers given out on its bus, so
// then none are, here or after.
void walk(walk_state &st, uint32_t bus, uint16_t up) {
    int start = st.n;
    st.n += pci_scan_bus(st.c, bus, st.out + st.n, st.max - st.n);
    for (int i = start; i < st.n; i++) st.out[i].up = up;
    if (clear_bridges(st.c, bus)) st.next = st.last + 1;
    int end = st.n;
    for (int i = start; i < end; i++) {
        pci_func &b = st.out[i];
        if (b.hdr_type != 1 || st.next > st.last) continue;
        uint32_t sec = st.next;
        set_buses(st.c, b.bdf, bus, sec, st.last);
        if ((rd(st.c, b.bdf, PCI_BR_BUSES) & 0x00ffff00u) != (st.last << 16 | sec << 8)) {
            set_buses(st.c, b.bdf, bus, 0, 0);
            continue;                                          // the numbers don't stick
        }
        st.next++;
        b.sec = static_cast<uint8_t>(sec);
        walk(st, sec, static_cast<uint16_t>(i + 1));
        b.sub = static_cast<uint8_t>(st.next - 1);
        set_buses(st.c, b.bdf, bus, sec, b.sub);
    }
}

// Where a BAR or window may go: the window's space, prefetchability.
bool fits_kind(const fdt_pci_window &w, const pci_bar &b, bool want64window) {
    if (w.prefetch && !b.prefetch) return false;
    if (b.kind == PCI_BAR_MEM32) return w.space == FDT_PCI_MEM32;
    return want64window ? w.space == FDT_PCI_MEM64 : w.space == FDT_PCI_MEM32;
}

// Try to put b in window i; true on success.
bool place_in(pci_alloc *a, int i, pci_bar *b) {
    const fdt_pci_window &w = a->w[i];
    uint64_t al = align_of(*b);
    uint64_t start = (a->next[i] + al - 1) & ~(al - 1);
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

// Work lists for pci_assign (not reentrant; the kernel holds pci_lock):
// every memory BAR and every window.
constexpr int MAX_ITEMS = 8 * PCI_MAX_FUNCS;
pci_bar *items[MAX_ITEMS];

// Largest alignment first; equal ones keep their order.
void sort_items(pci_bar **list, int k) {
    for (int i = 0; i < k; i++) {
        int big = i;
        for (int j = i + 1; j < k; j++)
            if (align_of(*list[j]) > align_of(*list[big])) big = j;
        pci_bar *t = list[big];
        for (int j = big; j > i; j--) list[j] = list[j - 1];
        list[i] = t;
    }
}

// Which of bridge B's windows holds item b: 1 (prefetchable) or 0 (a
// bridge without that window places nothing there: size_window).
int window_for(const pci_func &B, const pci_bar &b) { return b.prefetch && B.win_cap[1] ? 1 : 0; }

// Is fs[i] sitting behind a valid bridge index (parents come first)?
int parent_of(const pci_func *fs, int i) {
    int p = fs[i].up - 1;
    return fs[i].up && p < i && fs[p].hdr_type == 1 ? p : -1;
}

// What sits directly on bridge p (-1: the first bus) and goes in window g
// (any for the first bus): memory BARs and windows that have a size.
int collect(pci_func *fs, int n, int p, int g, pci_bar **list) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        int up = parent_of(fs, i);
        if (fs[i].up && up < 0) continue;                      // a broken `up`: never placed
        if (up != p) continue;
        for (int b = 0; b < 8 && k < MAX_ITEMS; b++) {
            pci_bar *x = b < 6 ? &fs[i].bar[b] : &fs[i].win[b - 6];
            if (!is_mem(*x)) continue;
            if (p >= 0 && window_for(fs[p], *x) != g) continue;
            list[k++] = x;
        }
    }
    return k;
}

// Size window g of bridge p from what it holds; each item's offset in it
// goes to item_off (by item). Overflow makes the window BAD.
void size_window(pci_func *fs, int n, int p, int g) {
    pci_bar &w = fs[p].win[g];
    w = {};
    if (!fs[p].win_cap[g]) return;
    int k = collect(fs, n, p, g, items);
    if (!k) return;
    sort_items(items, k);
    uint64_t cur = 0, al = PCI_BR_WINDOW_UNIT;
    bool all64 = true, bad = false;
    for (int i = 0; i < k; i++) {
        pci_bar *x = items[i];
        uint64_t a = align_of(*x);
        uint64_t at = (cur + a - 1) & ~(a - 1);
        if (at < cur || at + x->size < at) { bad = true; break; }
        x->pci = at;                                           // an offset until the window is placed
        cur = at + x->size;
        if (a > al) al = a;
        all64 &= x->kind == PCI_BAR_MEM64;
    }
    uint64_t size = (cur + PCI_BR_WINDOW_UNIT - 1) & ~(PCI_BR_WINDOW_UNIT - 1);
    if (bad || size < cur) { w.kind = PCI_BAR_BAD; return; }
    w.kind = g == 1 && fs[p].win_cap[1] == 2 && all64 ? PCI_BAR_MEM64 : PCI_BAR_MEM32;
    w.prefetch = static_cast<uint8_t>(g == 1);
    w.size = size;
    w.align = al;
}

// Can bridge (or function) i decode: none of its BARs BAD, every memory BAR placed.
bool all_placed(const pci_func &f) {
    for (int b = 0; b < 6; b++) {
        if (f.bar[b].kind == PCI_BAR_BAD) return false;
        if (is_mem(f.bar[b]) && !f.bar[b].placed) return false;
    }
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

extern "C" int pci_enumerate(const struct pci_cfg *c, uint32_t first, uint32_t last, struct pci_func *out, int max) {
    if (max <= 0 || first > 255) return 0;
    if (last > 255) last = 255;
    walk_state st{ c, out, max, 0, first + 1, last };
    walk(st, first, 0);
    return st.n;
}

extern "C" int pci_size_bars(const struct pci_cfg *c, struct pci_func *f) {
    for (int i = 0; i < 6; i++) f->bar[i] = {};
    f->win[0] = f->win[1] = {};
    f->win_cap[0] = f->win_cap[1] = 0;
    if (f->hdr_type > 1) return 0;
    int nbars = f->hdr_type == 1 ? 2 : 6;
    uint32_t bdf = f->bdf;
    uint32_t cmd = rd(c, bdf, PCI_CMD_STATUS) & 0xffff;
    uint32_t off = cmd & ~(PCI_CMD_MEMORY | PCI_CMD_IO);
    wr(c, bdf, PCI_CMD_STATUS, off);                           // decoding off, and it stays off: pci_program decides
    if (f->hdr_type == 1) {
        // Which windows the bridge has: writable base/limit bits; the
        // prefetchable one is 64-bit when its low nibble reads 1.
        uint32_t old = rd(c, bdf, PCI_BR_MEM);
        wr(c, bdf, PCI_BR_MEM, 0xffffffffu);
        f->win_cap[0] = (rd(c, bdf, PCI_BR_MEM) & 0xfff0fff0u) ? 1 : 0;
        wr(c, bdf, PCI_BR_MEM, old);
        old = rd(c, bdf, PCI_BR_PF);
        wr(c, bdf, PCI_BR_PF, 0xffffffffu);
        uint32_t m = rd(c, bdf, PCI_BR_PF);
        wr(c, bdf, PCI_BR_PF, old);
        f->win_cap[1] = !(m & 0xfff0fff0u) ? 0 : (m & 0xf) == 1 ? 2 : (m & 0xf) == 0 ? 1 : 0;
    }
    int bad = 0;
    for (int i = 0; i < nbars; i++) {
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
            if (i == nbars - 1) { b.kind = PCI_BAR_BAD; bad = 1; continue; }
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
    if (n > PCI_MAX_FUNCS) n = PCI_MAX_FUNCS;
    for (int i = 0; i < n; i++) {
        fs[i].blocked = 0;
        for (int b = 0; b < 6; b++) fs[i].bar[b].placed = 0;
        fs[i].win[0] = fs[i].win[1] = {};
    }
    // Windows bottom up: what is behind a bridge comes after it.
    for (int p = n - 1; p >= 0; p--)
        if (fs[p].hdr_type == 1)
            for (int g = 0; g < 2; g++) size_window(fs, n, p, g);
    // The first bus: BARs and windows in the host bridge's windows.
    int k = collect(fs, n, -1, 0, items);
    sort_items(items, k);
    for (int i = 0; i < k; i++) {
        pci_bar *b = items[i];
        bool done = false;
        for (int pass = 0; pass < 2 && !done; pass++) {
            bool want64 = b->kind == PCI_BAR_MEM64 && pass == 0;
            if (b->kind == PCI_BAR_MEM32 && pass == 1) break;
            for (int w = 0; w < a->n && !done; w++)
                if (fits_kind(a->w[w], *b, want64)) done = place_in(a, w, b);
        }
    }
    // Top down: a usable bridge's placed windows place what they hold.
    for (int p = 0; p < n; p++) {
        int up = parent_of(fs, p);
        if (fs[p].up && (up < 0 || fs[up].blocked || !all_placed(fs[up]))) fs[p].blocked = 1;
        if (fs[p].hdr_type != 1) continue;
        bool usable = !fs[p].blocked && all_placed(fs[p]);
        for (int g = 0; g < 2; g++) {
            pci_bar &w = fs[p].win[g];
            if (!usable) w.placed = 0;
            if (!w.placed) continue;
            int m = collect(fs, n, p, g, items);
            for (int i = 0; i < m; i++) {
                pci_bar *x = items[i];
                x->cpu = w.cpu + x->pci;                       // pci held the offset
                x->pci = w.pci + x->pci;
                x->placed = 1;
            }
        }
    }
    int missed = 0;
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 6; b++) missed += is_mem(fs[i].bar[b]) && !fs[i].bar[b].placed;
    return missed;
}

extern "C" int pci_program(const struct pci_cfg *c, struct pci_func *f) {
    f->decode = 0;
    uint32_t bdf = f->bdf;
    // Whatever happens below, I/O decoding (never placed) and memory
    // decoding start off: a BAR left at a stale address must not answer.
    // INTx starts off too: a function nobody drives must not hold a shared
    // level line high (pci_intx_register turns it on for a driver).
    uint32_t cmd = (rd(c, bdf, PCI_CMD_STATUS) & 0xffff & ~(PCI_CMD_MEMORY | PCI_CMD_IO)) | PCI_CMD_INTX_OFF;
    wr(c, bdf, PCI_CMD_STATUS, cmd);
    if (f->hdr_type > 1) return 0;
    bool on = !f->blocked && all_placed(*f);
    if (f->hdr_type == 1) {
        // Windows as placed, else closed (base above limit); I/O closed.
        const pci_bar &m = f->win[0], &p = f->win[1];
        if (on && m.placed) {
            uint64_t last = m.pci + m.size - 1;
            wr(c, bdf, PCI_BR_MEM, static_cast<uint32_t>((m.pci >> 16 & 0xfff0) | (last & 0xfff00000u)));
        } else {
            wr(c, bdf, PCI_BR_MEM, 0x0000fff0u);
        }
        if (on && p.placed) {
            uint64_t last = p.pci + p.size - 1;
            wr(c, bdf, PCI_BR_PF, static_cast<uint32_t>((p.pci >> 16 & 0xfff0) | (last & 0xfff00000u)));
            wr(c, bdf, PCI_BR_PF_BASE_HI, static_cast<uint32_t>(p.pci >> 32));
            wr(c, bdf, PCI_BR_PF_LIMIT_HI, static_cast<uint32_t>(last >> 32));
        } else {
            wr(c, bdf, PCI_BR_PF, 0x0000fff0u);              // base above limit whatever the upper halves
            wr(c, bdf, PCI_BR_PF_LIMIT_HI, 0);
        }
        wr(c, bdf, PCI_BR_IO, 0x00f0u);
    }
    if (!on) return 0;
    for (int i = 0; i < 6; i++) {                              // a bridge's BARs 2-5 are NONE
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

// The swizzle is observed (docs/CLEANROOM.md, boot case intx-observe): each
// bridge passes pin p of device d on its secondary bus up as pin
// ((p - 1 + d) mod 4) + 1. `up` always points at an earlier bridge, so the
// walk ends.
extern "C" int pci_intx_route(const struct pci_func *fs, int n, int i, int *top, uint8_t *pin) {
    if (i < 0 || i >= n || fs[i].pin < 1 || fs[i].pin > 4) return -1;
    unsigned p = fs[i].pin;
    int c = i;
    while (fs[c].up) {
        int b = fs[c].up - 1;
        if (b >= c || fs[b].hdr_type != 1) return -1;
        p = (p - 1 + PCI_DEV(fs[c].bdf)) % 4 + 1;
        c = b;
    }
    *top = c;
    *pin = static_cast<uint8_t>(p);
    return 0;
}
