/* Host tests for the pure PCI core (kernel/drivers/pci_core.cpp, decision
 * 028) on a model of configuration space: BARs that keep their type bits
 * and drop the address bits below their size, a Command register with the
 * writable bits QEMU showed (docs/CLEANROOM.md), capability lists, and
 * bridges (type 1) that route configuration requests by their bus numbers
 * the way QEMU was seen to: a request for a bridge's secondary bus reaches
 * the functions behind it, one for a bus above that and up to its
 * subordinate goes on to the bridges behind it; the first bridge that
 * claims a bus wins. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "pci.h"
#include "virtio_pci.h"
#include "msi.h"

struct mfunc {
    int present;
    uint32_t id, class_rev;
    uint8_t hdr;               /* with the multi-function bit */
    uint16_t cmd, status;
    uint8_t pin;
    uint32_t ro[6];            /* read-only low bits of each BAR (type bits) */
    uint32_t amask[6];         /* writable address bits */
    uint32_t bar[6];
    uint8_t bytes[512];        /* everything else (capabilities; 0x100 on is extended space) */
    int sized_decoding;        /* a BAR got all ones while decoding was on */
    /* Bridges (header type 1): dwords 0x18-0x2c as observed. */
    uint32_t d18, d1c, d20, d24, d28, d2c;
    int pf64;                  /* prefetchable window low nibbles 1 (64-bit) */
    int no_pf;                 /* no prefetchable window (reads 0) */
    int no_mem;                /* no memory window (reads 0) */
    int bus_ro;                /* dword 0x18 can't be written */
    int b3;                    /* dword 0x18's fourth byte is writable (the PCI bridge) */
    /* Functions behind a bridge (deep[] only). */
    struct mfunc *upb;
    int dev, fn;
};

static struct mfunc model[32][8];          /* bus 0 */
static struct mfunc deep[96];              /* behind bridges */
static int ndeep;

static int is_br(const struct mfunc *m) { return m->present && (m->hdr & 0x7f) == 1; }
static uint32_t sec_of(const struct mfunc *m) { return m->d18 >> 8 & 0xff; }
static uint32_t sub_of(const struct mfunc *m) { return m->d18 >> 16 & 0xff; }

static struct mfunc *behind(const struct mfunc *br, uint32_t dev, uint32_t fn) {
    for (int i = 0; i < ndeep; i++)
        if (deep[i].present && deep[i].upb == br && (uint32_t)deep[i].dev == dev && (uint32_t)deep[i].fn == fn)
            return &deep[i];
    return NULL;
}

/* A function that exists: function 0, or one of a device whose function 0
 * says it has more (a "function 3" of a single-function device is not
 * there at all, so it claims no bus either). */
static int visible(const struct mfunc *m, const struct mfunc *parent) {
    if (!parent) {
        int d = (int)((m - &model[0][0]) / 8), f = (int)((m - &model[0][0]) % 8);
        return f == 0 || (model[d][0].present && (model[d][0].hdr & PCI_HDR_MULTI));
    }
    if (m->fn == 0) return 1;
    const struct mfunc *z = behind(parent, (uint32_t)m->dev, 0);
    return z && (z->hdr & PCI_HDR_MULTI);
}

/* A request for bus `bus` arriving below `parent` (NULL: the first bus):
 * the bridge there that claims it takes it. Two bridges claiming one bus
 * is a numbering bug (real hardware would see two answers). */
static struct mfunc *route(const struct mfunc *parent, uint32_t bus, uint32_t dev, uint32_t fn) {
    int n = parent ? ndeep : 32 * 8;
    struct mfunc *claim = NULL;
    int claims = 0;
    for (int i = 0; i < n; i++) {
        struct mfunc *x = parent ? &deep[i] : &model[i / 8][i % 8];
        if (!is_br(x) || (parent && x->upb != parent) || !visible(x, parent)) continue;
        if (sec_of(x) == bus || (sec_of(x) < bus && bus <= sub_of(x))) {
            if (!claims++) claim = x;
        }
    }
    CHECK(claims <= 1);
    if (!claim) return NULL;
    return sec_of(claim) == bus ? behind(claim, dev, fn) : route(claim, bus, dev, fn);
}

static struct mfunc *at(uint32_t bdf) {
    if (PCI_BUS(bdf) != 0) return route(NULL, PCI_BUS(bdf), PCI_DEV(bdf), PCI_FN(bdf));
    struct mfunc *m = &model[PCI_DEV(bdf)][PCI_FN(bdf)];
    return m->present ? m : NULL;
}

/* The number of BARs a function has: 6, or 2 for a bridge. */
static int nbars(const struct mfunc *m) { return is_br(m) ? 2 : 6; }

static uint32_t m_read(void *ctx, uint32_t bdf, uint32_t off) {
    (void)ctx;
    CHECK(off % 4 == 0 && off < 4096);
    struct mfunc *m = at(bdf);
    if (!m) return 0xffffffffu;
    switch (off) {
    case PCI_ID: return m->id;
    case PCI_CMD_STATUS: return m->cmd | (uint32_t)m->status << 16;
    case PCI_CLASS_REV: return m->class_rev;
    case PCI_HDR_DWORD: return (uint32_t)m->hdr << 16;
    case PCI_INT_DWORD: return (uint32_t)m->pin << 8;
    }
    if (is_br(m)) {
        switch (off) {
        case 0x18: return m->d18;
        case 0x1c: return m->d1c;
        case 0x20: return m->d20;
        case 0x24: return m->d24;
        case 0x28: return m->d28;
        case 0x2c: return m->d2c;
        }
    }
    if (off >= PCI_BAR0 && off < PCI_BAR0 + 4u * (uint32_t)nbars(m)) return m->bar[(off - PCI_BAR0) / 4];
    if (off < 512) return m->bytes[off] | m->bytes[off + 1] << 8 | m->bytes[off + 2] << 16 | (uint32_t)m->bytes[off + 3] << 24;
    return 0;
}

static void m_write(void *ctx, uint32_t bdf, uint32_t off, uint32_t v) {
    (void)ctx;
    CHECK(off % 4 == 0 && off < 4096);
    struct mfunc *m = at(bdf);
    if (!m) return;
    if (off == PCI_CMD_STATUS) { m->cmd = (uint16_t)(v & 0x0507); return; }
    if (off >= 0x40 && off < 0x100 && m->bytes[off] == PCI_CAP_MSIX) {   /* the two bits QEMU lets through */
        m->bytes[off + 3] = (uint8_t)((m->bytes[off + 3] & 0x3f) | (v >> 24 & 0xc0));
        return;
    }
    if (is_br(m)) {
        uint32_t lo = m->pf64 ? 0x00010001u : 0;
        switch (off) {
        case 0x18: if (!m->bus_ro) m->d18 = v & (m->b3 ? 0xffffffffu : 0x00ffffffu); return;
        case 0x1c: m->d1c = v & 0xf0f0u; return;
        case 0x20: m->d20 = m->no_mem ? 0 : v & 0xfff0fff0u; return;
        case 0x24: m->d24 = m->no_pf ? 0 : (v & 0xfff0fff0u) | lo; return;
        case 0x28: m->d28 = m->pf64 && !m->no_pf ? v : 0; return;
        case 0x2c: m->d2c = m->pf64 && !m->no_pf ? v : 0; return;
        }
    }
    if (off >= PCI_BAR0 && off < PCI_BAR0 + 4u * (uint32_t)nbars(m)) {
        int i = (int)(off - PCI_BAR0) / 4;
        if (v == 0xffffffffu && (m->cmd & PCI_CMD_MEMORY)) m->sized_decoding = 1;
        m->bar[i] = (v & m->amask[i]) | m->ro[i];
    }
}

static const struct pci_cfg cfg = { m_read, m_write, NULL };

/* BAR specs: a 32-bit or 64-bit memory BAR of size bytes, an I/O BAR. */
static void bar32(struct mfunc *m, int i, uint32_t size, int pf) {
    m->ro[i] = pf ? 8 : 0;
    m->amask[i] = ~(size - 1) & ~0xfu;
    m->bar[i] = m->ro[i];
}
static void bar64(struct mfunc *m, int i, uint64_t size, int pf) {
    uint64_t mask = ~(size - 1);
    m->ro[i] = 4 | (pf ? 8 : 0);
    m->amask[i] = (uint32_t)mask & ~0xfu;
    m->ro[i + 1] = 0;
    m->amask[i + 1] = (uint32_t)(mask >> 32);
    m->bar[i] = m->ro[i];
    m->bar[i + 1] = 0;
}
static void bario(struct mfunc *m, int i, uint32_t size) {
    m->ro[i] = 1;
    m->amask[i] = ~(size - 1) & ~0x3u;
    m->bar[i] = 1;
}

static struct mfunc *add(int dev, int fn, uint16_t vendor, uint16_t device, int multi) {
    struct mfunc *m = &model[dev][fn];
    memset(m, 0, sizeof *m);
    m->present = 1;
    m->id = vendor | (uint32_t)device << 16;
    m->class_rev = 0x00ff0001;
    m->hdr = multi ? PCI_HDR_MULTI : 0;
    return m;
}

/* A bridge on bus 0 or behind another (up), with a 64-bit prefetchable
 * window, as both QEMU bridges are. */
static void make_bridge(struct mfunc *m) {
    m->hdr = 1;
    m->pf64 = 1;
    m->d24 = 0x00010001u;
    m->class_rev = 0x06040000;
}
static struct mfunc *add_deep(struct mfunc *up, int dev, int fn, uint16_t vendor, uint16_t device) {
    struct mfunc *m = &deep[ndeep++];
    memset(m, 0, sizeof *m);
    m->present = 1;
    m->id = vendor | (uint32_t)device << 16;
    m->class_rev = 0x00ff0001;
    m->upb = up;
    m->dev = dev;
    m->fn = fn;
    return m;
}
static void reset_model(void) {
    memset(model, 0, sizeof model);
    memset(deep, 0, sizeof deep);
    ndeep = 0;
}

static uint64_t bar_reg(const struct mfunc *m, int i, int is64) {
    uint64_t v = m->bar[i] & ~0xfu;
    if (is64) v |= (uint64_t)m->bar[i + 1] << 32;
    return v;
}

/* QEMU virt's windows (P0's dumped tree). */
static const struct fdt_pci_window qemu_w[3] = {
    { FDT_PCI_IO, 0, 0x0, 0x3eff0000, 0x10000 },
    { FDT_PCI_MEM32, 0, 0x10000000, 0x10000000, 0x2eff0000 },
    { FDT_PCI_MEM64, 0, 0x8000000000ull, 0x8000000000ull, 0x8000000000ull },
};

static void test_scan_and_size(void) {
    memset(model, 0, sizeof model);
    add(0, 0, 0x1b36, 0x0008, 0);                          /* host bridge: no BARs */
    struct mfunc *v = add(1, 0, 0x1af4, 0x1042, 0);        /* virtio-blk-like */
    v->pin = 1;
    v->cmd = 0x0007;                                       /* firmware left decoding on */
    bar32(v, 1, 0x1000, 0);
    bar64(v, 4, 0x4000, 1);
    v->bar[1] = 0x12345000;                                /* stale addresses, to be put back */
    v->bar[4] = 0x00200000 | 0xc;
    v->bar[5] = 0x1;
    v->class_rev = 0x01000001;
    add(3, 0, 0x1af4, 0x1044, 1);                          /* multi-function: 0, 1, 5 */
    add(3, 1, 0x1af4, 0x1044, 0);
    add(3, 5, 0x1af4, 0x1044, 0);
    add(4, 0, 0x1af4, 0x1050, 0);                          /* single: fn 2 must not be scanned */
    add(4, 2, 0xdead, 0xbeef, 0);
    struct mfunc *b = add(6, 0, 0x1234, 0x5678, 0);        /* odd BARs */
    bario(b, 0, 0x100);
    bar64(b, 1, 0x200000000ull, 1);                        /* 8 GiB */
    b->amask[3] = 0xffff5000; b->ro[3] = 0;                /* not a power of two */
    b->amask[5] = 0xfffff000; b->ro[5] = 4; b->bar[5] = 4;   /* 64-bit in the last slot, */
    memset(b->bytes + 0x28, 0xff, 4);                      /* with an answering dword after it */
    struct mfunc *rt = add(9, 0, 0x1234, 0x0001, 0);       /* reserved type 01; pin byte 7 */
    rt->ro[0] = 2; rt->amask[0] = 0xfffff000; rt->bar[0] = 2;
    rt->pin = 7;
    add(10, 0, 0xffff, 0x1234, 0);                         /* vendor 0xffff: absent */
    struct mfunc *br = add(7, 0, 0x1b36, 0x000c, 0);       /* a bridge (type 1): no BARs now */
    br->hdr = 1;
    br->cmd = 0x0003;
    bar32(br, 0, 0x1000, 0);
    struct mfunc *io16 = add(8, 0, 0x1234, 0x0016, 0);     /* an I/O BAR decoding 16 bits only */
    io16->ro[0] = 1; io16->amask[0] = 0x0000ff80; io16->bar[0] = 1;
    io16->ro[1] = 1; io16->amask[1] = 0x0000ff7c; io16->bar[1] = 1;   /* an odd one */

    struct pci_func f[PCI_MAX_FUNCS];
    int n = pci_scan_bus(&cfg, 0, f, PCI_MAX_FUNCS);
    CHECK(n == 10);
    if (n != 10) return;
    CHECK(f[0].bdf == PCI_BDF(0, 0, 0) && f[0].vendor == 0x1b36 && f[0].device == 0x0008);
    CHECK(f[1].bdf == PCI_BDF(0, 1, 0) && f[1].pin == 1 && f[1].class_rev == 0x01000001);
    CHECK(f[2].bdf == PCI_BDF(0, 3, 0) && f[3].bdf == PCI_BDF(0, 3, 1) && f[4].bdf == PCI_BDF(0, 3, 5));
    CHECK(f[2].hdr_type == 0);                             /* multi-function bit taken off */
    CHECK(f[5].bdf == PCI_BDF(0, 4, 0) && f[6].bdf == PCI_BDF(0, 6, 0) && f[7].bdf == PCI_BDF(0, 7, 0));
    CHECK(f[7].hdr_type == 1);
    CHECK(pci_scan_bus(&cfg, 0, f, 3) == 3);               /* capped */
    CHECK(pci_scan_bus(&cfg, 0, f, 0) == 0);
    CHECK(pci_scan_bus(&cfg, 1, f, 8) == 0);               /* nothing on bus 1 */
    n = pci_scan_bus(&cfg, 0, f, PCI_MAX_FUNCS);

    CHECK(pci_size_bars(&cfg, &f[1]) == 0);
    CHECK(f[1].bar[0].kind == PCI_BAR_NONE);
    CHECK(f[1].bar[1].kind == PCI_BAR_MEM32 && f[1].bar[1].size == 0x1000 && !f[1].bar[1].prefetch);
    CHECK(f[1].bar[4].kind == PCI_BAR_MEM64 && f[1].bar[4].size == 0x4000 && f[1].bar[4].prefetch);
    CHECK(f[1].bar[5].kind == PCI_BAR_NONE);               /* upper half */
    CHECK(!v->sized_decoding);                             /* decoding off while sizing */
    CHECK(v->cmd == 0x0004);                               /* decoding left off, the rest kept */
    CHECK(v->bar[1] == 0x12345000 && v->bar[4] == (0x00200000 | 0xc) && v->bar[5] == 0x1);   /* BARs put back */
    for (int i = 0; i < 6; i++) CHECK(!f[1].bar[i].placed);

    CHECK(pci_size_bars(&cfg, &f[6]) == -1);
    CHECK(f[6].bar[0].kind == PCI_BAR_IO && f[6].bar[0].size == 0x100);
    CHECK(f[6].bar[1].kind == PCI_BAR_MEM64 && f[6].bar[1].size == 0x200000000ull && f[6].bar[1].prefetch);
    CHECK(f[6].bar[3].kind == PCI_BAR_BAD);
    CHECK(f[6].bar[5].kind == PCI_BAR_BAD);
    CHECK(pci_size_bars(&cfg, &f[0]) == 0);
    for (int i = 0; i < 6; i++) CHECK(f[0].bar[i].kind == PCI_BAR_NONE);
    CHECK(pci_size_bars(&cfg, &f[7]) == 0);                /* type 1: BARs 0-1 only */
    CHECK(f[7].bar[0].kind == PCI_BAR_MEM32 && f[7].bar[0].size == 0x1000);
    for (int i = 1; i < 6; i++) CHECK(f[7].bar[i].kind == PCI_BAR_NONE);
    CHECK(f[7].win_cap[0] == 1 && f[7].win_cap[1] == 1);   /* a 32-bit prefetchable window */
    CHECK(pci_program(&cfg, &f[7]) == 0 && !f[7].decode);  /* its BAR isn't placed */
    CHECK(!(br->cmd & (PCI_CMD_MEMORY | PCI_CMD_IO)));
    CHECK(pci_size_bars(&cfg, &f[8]) == 0);                /* I/O BARs are never BAD */
    CHECK(f[8].bar[0].kind == PCI_BAR_IO && f[8].bar[0].size == 0x80);
    CHECK(f[8].bar[1].kind == PCI_BAR_IO && f[8].bar[1].size == 0);
    CHECK(f[9].bdf == PCI_BDF(0, 9, 0) && f[9].pin == 0);   /* pin byte out of range: none */
    CHECK(pci_size_bars(&cfg, &f[9]) == -1 && f[9].bar[0].kind == PCI_BAR_BAD);
    /* A function whose BAR found no room: decoding off, even though
     * firmware had left it on. */
    CHECK(pci_program(&cfg, &f[1]) == 0 && !f[1].decode);
    CHECK(!(v->cmd & (PCI_CMD_MEMORY | PCI_CMD_IO)) && (v->cmd & 0x4));
    CHECK(v->bar[1] == 0x12345000);                         /* BARs not written */
}

/* A function with the given memory BARs, sized. */
static struct pci_func one(int dev, const uint64_t *sizes, const int *is64, const int *pf, int nb) {
    struct mfunc *m = add(dev, 0, 0x1af4, (uint16_t)(0x1000 + dev), 0);
    for (int i = 0, slot = 0; i < nb; i++) {
        if (is64[i]) { bar64(m, slot, sizes[i], pf[i]); slot += 2; }
        else { bar32(m, slot, (uint32_t)sizes[i], pf[i]); slot += 1; }
    }
    struct pci_func f;
    memset(&f, 0, sizeof f);
    f.bdf = PCI_BDF(0, dev, 0);
    CHECK(pci_size_bars(&cfg, &f) == 0);
    return f;
}

static void test_assign(void) {
    memset(model, 0, sizeof model);
    struct pci_alloc a;
    struct pci_func f[4];
    /* 32-bit BARs of 4 KiB, 1 MiB and 64 KiB; a 64-bit 16 KiB one. */
    f[0] = one(1, (const uint64_t[]){ 0x1000, 0x100000 }, (const int[]){ 0, 0 }, (const int[]){ 0, 0 }, 2);
    f[1] = one(2, (const uint64_t[]){ 0x10000, 0x4000 }, (const int[]){ 0, 1 }, (const int[]){ 0, 1 }, 2);
    pci_alloc_init(&a, qemu_w, 3);
    CHECK(pci_assign(&a, f, 2) == 0);
    /* Largest first: 1 MiB at the window's base, then 64 KiB, then 4 KiB. */
    CHECK(f[0].bar[1].placed && f[0].bar[1].pci == 0x10000000 && f[0].bar[1].cpu == 0x10000000);
    CHECK(f[1].bar[0].placed && f[1].bar[0].pci == 0x10100000);
    CHECK(f[0].bar[0].placed && f[0].bar[0].pci == 0x10110000);
    CHECK(f[1].bar[1].placed && f[1].bar[1].pci == 0x8000000000ull && f[1].bar[1].cpu == 0x8000000000ull);
    CHECK(pci_program(&cfg, &f[0]) == 1 && pci_program(&cfg, &f[1]) == 1);
    CHECK(f[0].decode && f[1].decode);
    CHECK(bar_reg(&model[1][0], 0, 0) == 0x10110000 && bar_reg(&model[1][0], 1, 0) == 0x10000000);
    CHECK(bar_reg(&model[2][0], 0, 0) == 0x10100000 && bar_reg(&model[2][0], 1, 1) == 0x8000000000ull);
    CHECK(model[1][0].cmd & PCI_CMD_MEMORY);
    CHECK((model[2][0].bar[1] & 0xf) == 0xc);              /* type bits kept */

    /* A bad BAR beside a placed one: no decoding. */
    memset(model, 0, sizeof model);
    {
        struct mfunc *m = add(1, 0, 0x1af4, 0x1001, 0);
        bar32(m, 0, 0x1000, 0);
        m->amask[1] = 0xffff5000;
        struct pci_func g;
        memset(&g, 0, sizeof g);
        g.bdf = PCI_BDF(0, 1, 0);
        CHECK(pci_size_bars(&cfg, &g) == -1);
        pci_alloc_init(&a, qemu_w, 3);
        CHECK(pci_assign(&a, &g, 1) == 0 && g.bar[0].placed);
        CHECK(pci_program(&cfg, &g) == 0 && !(m->cmd & PCI_CMD_MEMORY));
    }
    /* A window one byte short of a BAR; a "64-bit" window below 4 GiB takes
     * no 32-bit BAR. */
    memset(model, 0, sizeof model);
    {
        const struct fdt_pci_window ws[2] = { { FDT_PCI_MEM32, 0, 0x40000000, 0x40000000, 0xffff },
                                              { FDT_PCI_MEM64, 0, 0x50000000, 0x50000000, 0x100000 } };
        f[0] = one(1, (const uint64_t[]){ 0x10000 }, (const int[]){ 0 }, (const int[]){ 0 }, 1);
        pci_alloc_init(&a, ws, 2);
        CHECK(pci_assign(&a, f, 1) == 1 && !f[0].bar[0].placed);
    }

    /* Equal sizes keep their order: slot 0 before slot 1, function 1 before 2. */
    memset(model, 0, sizeof model);
    f[0] = one(1, (const uint64_t[]){ 0x1000, 0x1000 }, (const int[]){ 0, 0 }, (const int[]){ 0, 0 }, 2);
    f[1] = one(2, (const uint64_t[]){ 0x1000 }, (const int[]){ 0 }, (const int[]){ 0 }, 1);
    pci_alloc_init(&a, qemu_w, 3);
    CHECK(pci_assign(&a, f, 2) == 0);
    CHECK(f[0].bar[0].pci == 0x10000000 && f[0].bar[1].pci == 0x10001000 && f[1].bar[0].pci == 0x10002000);

    /* No 64-bit window: a 64-bit BAR goes in the 32-bit one; one too big for
     * it is left unplaced and its function's decoding stays off. */
    memset(model, 0, sizeof model);
    f[0] = one(1, (const uint64_t[]){ 0x4000 }, (const int[]){ 1 }, (const int[]){ 1 }, 1);
    f[1] = one(2, (const uint64_t[]){ 0x80000000ull, 0x1000 }, (const int[]){ 1, 0 }, (const int[]){ 1, 0 }, 2);
    pci_alloc_init(&a, qemu_w, 2);
    CHECK(pci_assign(&a, f, 2) == 1);
    CHECK(f[0].bar[0].placed && f[0].bar[0].pci == 0x10000000);
    CHECK(!f[1].bar[0].placed);
    CHECK(f[1].bar[2].placed && f[1].bar[2].pci == 0x10004000);
    CHECK(pci_program(&cfg, &f[0]) == 1);
    CHECK(pci_program(&cfg, &f[1]) == 0 && !f[1].decode);
    CHECK(!(model[2][0].cmd & PCI_CMD_MEMORY));

    /* A prefetchable-only window takes no plain BAR; a window whose CPU and
     * bus addresses differ; an unaligned window base; a "32-bit" window
     * above 4 GiB takes no 32-bit BAR. */
    memset(model, 0, sizeof model);
    const struct fdt_pci_window w2[2] = {
        { FDT_PCI_MEM64, 1, 0x100000000ull, 0x500000000ull, 0x100000000ull },
        { FDT_PCI_MEM32, 0, 0x1000, 0x20001000, 0x100000 },
    };
    f[0] = one(1, (const uint64_t[]){ 0x10000, 0x10000 }, (const int[]){ 1, 1 }, (const int[]){ 0, 1 }, 2);
    f[1] = one(2, (const uint64_t[]){ 0x80000 }, (const int[]){ 0 }, (const int[]){ 0 }, 1);
    pci_alloc_init(&a, w2, 2);
    CHECK(pci_assign(&a, f, 2) == 1);                       /* 512 KiB + 64 KiB don't fit in 1 MiB - 4 KiB */
    CHECK(f[0].bar[2].placed && f[0].bar[2].pci == 0x100000000ull && f[0].bar[2].cpu == 0x500000000ull);
    CHECK(f[1].bar[0].placed && f[1].bar[0].pci == 0x80000 && f[1].bar[0].cpu == 0x20080000);
    CHECK(!f[0].bar[0].placed);                            /* plain 64 KiB: no room left below the 1 MiB end */
    memset(model, 0, sizeof model);
    const struct fdt_pci_window w4[1] = { { FDT_PCI_MEM32, 0, 0x200000000ull, 0x200000000ull, 0x100000 } };
    f[0] = one(1, (const uint64_t[]){ 0x1000, 0x1000 }, (const int[]){ 0, 1 }, (const int[]){ 0, 0 }, 2);
    pci_alloc_init(&a, w4, 1);
    CHECK(pci_assign(&a, f, 1) == 1);                       /* the 32-bit BAR can't go above 4 GiB */
    CHECK(!f[0].bar[0].placed && f[0].bar[1].placed && f[0].bar[1].pci == 0x200000000ull);

    /* Exactly full; one byte more is not. */
    memset(model, 0, sizeof model);
    const struct fdt_pci_window w3[1] = { { FDT_PCI_MEM32, 0, 0x40000000, 0x40000000, 0x20000 } };
    f[0] = one(1, (const uint64_t[]){ 0x10000, 0x10000 }, (const int[]){ 0, 0 }, (const int[]){ 0, 0 }, 2);
    pci_alloc_init(&a, w3, 1);
    CHECK(pci_assign(&a, f, 1) == 0);
    f[1] = one(2, (const uint64_t[]){ 0x10 }, (const int[]){ 0 }, (const int[]){ 0 }, 1);
    CHECK(pci_assign(&a, &f[1], 1) == 1);
    /* No windows at all; more than 4 windows are cut to 4. */
    pci_alloc_init(&a, qemu_w, 0);
    CHECK(pci_assign(&a, &f[1], 1) == 1);
    struct fdt_pci_window w5[6];
    for (int i = 0; i < 6; i++) w5[i] = qemu_w[1];
    pci_alloc_init(&a, w5, 6);
    CHECK(a.n == 4);
}

static void test_caps(void) {
    memset(model, 0, sizeof model);
    struct mfunc *m = add(1, 0, 0x1af4, 0x1041, 0);
    m->status = PCI_STATUS_CAPS;
    m->bytes[0x34] = 0x40;
    m->bytes[0x40] = 0x09; m->bytes[0x41] = 0x50;
    m->bytes[0x50] = 0x11; m->bytes[0x51] = 0x60;
    m->bytes[0x60] = 0x09; m->bytes[0x61] = 0x00;
    uint8_t id = 0;
    uint32_t p = pci_cap_next(&cfg, PCI_BDF(0, 1, 0), 0, &id);
    CHECK(p == 0x40 && id == 0x09);
    p = pci_cap_next(&cfg, PCI_BDF(0, 1, 0), p, &id);
    CHECK(p == 0x50 && id == 0x11);
    p = pci_cap_next(&cfg, PCI_BDF(0, 1, 0), p, &id);
    CHECK(p == 0x60 && id == 0x09);
    CHECK(pci_cap_next(&cfg, PCI_BDF(0, 1, 0), p, &id) == 0);
    /* A loop ends within 48 steps. */
    m->bytes[0x61] = 0x40;
    int steps = 0;
    for (p = pci_cap_next(&cfg, PCI_BDF(0, 1, 0), 0, &id); p; p = pci_cap_next(&cfg, PCI_BDF(0, 1, 0), p, &id))
        if (++steps > 200) break;
    CHECK(steps <= 48);
    /* Pointers into the header or unaligned end the list. */
    m->bytes[0x61] = 0x3c;
    CHECK(pci_cap_next(&cfg, PCI_BDF(0, 1, 0), 0x60, &id) == 0);
    m->bytes[0x61] = 0x71;
    CHECK(pci_cap_next(&cfg, PCI_BDF(0, 1, 0), 0x60, &id) == 0);
    /* No Status bit: no list, whatever the pointer says. */
    m->status = 0;
    CHECK(pci_cap_next(&cfg, PCI_BDF(0, 1, 0), 0, &id) == 0);
    /* A capability at 0xfc: its header is the last dword. */
    m->status = PCI_STATUS_CAPS;
    m->bytes[0x34] = 0xfc;
    m->bytes[0xfc] = 0x05; m->bytes[0xfd] = 0x00;
    CHECK(pci_cap_next(&cfg, PCI_BDF(0, 1, 0), 0, &id) == 0xfc && id == 0x05);
    /* Absent function. */
    CHECK(pci_cap_next(&cfg, PCI_BDF(0, 9, 0), 0, &id) == 0);
}

/* Random configuration space: whatever it holds, placed BARs are inside a
 * window, aligned to their size, never overlap, and every access stays in
 * the function's 4 KiB (the model CHECKs). */
static void test_fuzz(void) {
    srand(1028);
    for (int round = 0; round < 20000; round++) {
        memset(model, 0, sizeof model);
        for (int d = 0; d < 32; d++)
            for (int fn = 0; fn < 8; fn++) {
                if (rand() % (fn ? 6 : 2)) continue;
                struct mfunc *m = &model[d][fn];
                m->present = 1;
                m->id = (uint32_t)rand() | 1;
                m->hdr = (uint8_t)rand();
                m->status = (uint16_t)rand();
                m->cmd = (uint16_t)rand() & 0x0507;
                for (int i = 0; i < 6; i++) {
                    m->ro[i] = (uint32_t)rand() & 0xf;
                    int sh = rand() % 40;
                    m->amask[i] = rand() % 8 ? (sh < 32 ? ~0u << sh : 0) & ~0xfu : (uint32_t)rand();
                    m->bar[i] = ((uint32_t)rand() & m->amask[i]) | m->ro[i];   /* stale address */
                }
                for (int i = 0; i < 256; i++) m->bytes[i] = (uint8_t)rand();
            }
        struct pci_func f[PCI_MAX_FUNCS];
        int n = pci_scan_bus(&cfg, 0, f, PCI_MAX_FUNCS);
        CHECK(n >= 0 && n <= PCI_MAX_FUNCS);
        for (int i = 0; i < n; i++) {
            pci_size_bars(&cfg, &f[i]);
            uint8_t id;
            int steps = 0;
            for (uint32_t p = pci_cap_next(&cfg, f[i].bdf, 0, &id); p && steps < 100;
                 p = pci_cap_next(&cfg, f[i].bdf, p, &id))
                steps++;
            CHECK(steps <= 48);
        }
        struct pci_alloc a;
        pci_alloc_init(&a, qemu_w, 3);
        pci_assign(&a, f, n);
        uint64_t lo[6 * PCI_MAX_FUNCS], hi[6 * PCI_MAX_FUNCS];
        int k = 0;
        for (int i = 0; i < n; i++) {
            struct mfunc *m = at(f[i].bdf);
            CHECK(m && !m->sized_decoding);                     /* never sized while decoding */
            uint32_t before[6];
            memcpy(before, m->bar, sizeof before);
            int on = pci_program(&cfg, &f[i]);
            CHECK(on == f[i].decode);
            CHECK(!(m->cmd & PCI_CMD_IO));                      /* I/O decoding never on */
            CHECK(m->cmd & PCI_CMD_INTX_OFF);                   /* INTx off until a driver registers */
            CHECK(!!(m->cmd & PCI_CMD_MEMORY) == on);           /* memory decoding exactly when reported */
            if (!on) CHECK(!memcmp(before, m->bar, sizeof before));   /* nothing written */
            for (int b = 0; on && b < 6; b++) {                 /* the registers hold what was placed */
                const struct pci_bar *bar = &f[i].bar[b];
                if (bar->kind == PCI_BAR_MEM32) CHECK((m->bar[b] & ~0xfu) == bar->pci);
                if (bar->kind == PCI_BAR_MEM64)
                    CHECK(((m->bar[b] & ~0xfu) | (uint64_t)(m->bar[b + 1] & ~m->ro[b + 1]) << 32) ==
                          (bar->pci & ~((uint64_t)m->ro[b + 1] << 32)));   /* the model's random ro bits aside */
            }
            for (int b = 0; b < 6; b++) {
                const struct pci_bar *bar = &f[i].bar[b];
                if (!bar->placed) continue;
                CHECK(bar->kind == PCI_BAR_MEM32 || bar->kind == PCI_BAR_MEM64);
                CHECK(bar->size && (bar->size & (bar->size - 1)) == 0 && bar->pci % bar->size == 0);
                int inside = 0;
                for (int w = 1; w < 3; w++)
                    inside |= bar->pci >= qemu_w[w].pci && bar->pci + bar->size <= qemu_w[w].pci + qemu_w[w].size;
                CHECK(inside);
                if (bar->kind == PCI_BAR_MEM32) CHECK(bar->pci + bar->size <= 0x100000000ull);
                lo[k] = bar->pci;
                hi[k++] = bar->pci + bar->size;
            }
        }
        for (int x = 0; x < k; x++)
            for (int y = x + 1; y < k; y++) CHECK(hi[x] <= lo[y] || hi[y] <= lo[x]);
    }
}

/* Where a bridge's window registers say it forwards: [lo, hi] inclusive,
 * or lo > hi when closed. */
static void np_window(const struct mfunc *m, uint64_t *lo, uint64_t *hi) {
    *lo = (uint64_t)(m->d20 & 0xfff0) << 16;
    *hi = (uint64_t)(m->d20 >> 16 & 0xfff0) << 16 | 0xfffff;
}
static void pf_window(const struct mfunc *m, uint64_t *lo, uint64_t *hi) {
    *lo = (uint64_t)(m->d24 & 0xfff0) << 16 | (uint64_t)m->d28 << 32;
    *hi = ((uint64_t)(m->d24 >> 16 & 0xfff0) << 16 | 0xfffff) | (uint64_t)m->d2c << 32;
}
static int find(const struct pci_func *f, int n, uint32_t bdf) {
    for (int i = 0; i < n; i++)
        if (f[i].bdf == bdf) return i;
    return -1;
}
static int inside(const struct pci_bar *b, uint64_t lo, uint64_t hi) {
    return b->placed && lo <= hi && b->pci >= lo && b->pci + b->size - 1 <= hi;
}
/* Do bridge br's registers forward [lo, hi] (memory decoding on, one of
 * its windows covering it)? */
static int forwards(const struct mfunc *br, uint64_t lo, uint64_t hi) {
    uint64_t a, b;
    if (!(br->cmd & PCI_CMD_MEMORY)) return 0;
    if (!br->no_mem) { np_window(br, &a, &b); if (a <= b && lo >= a && hi <= b) return 1; }
    if (!br->no_pf) { pf_window(br, &a, &b); if (a <= b && lo >= a && hi <= b) return 1; }
    return 0;
}

/* Bridges: bus numbers depth-first, windows through the bridges. The QEMU
 * layout of the boot case pci-bridge: an rng-like device on bus 0; a root
 * port with one behind it; a root port with a PCI bridge behind it and two
 * devices behind that (one with a 32-bit prefetchable BAR); an empty root
 * port with stale bus numbers. */
static struct mfunc *rng_like(struct mfunc *m) {
    bar32(m, 1, 0x1000, 0);
    bar64(m, 4, 0x4000, 1);
    m->pin = 1;
    return m;
}
static void build_tree(struct mfunc **rp1, struct mfunc **rp2, struct mfunc **pb, struct mfunc **rp3) {
    reset_model();
    rng_like(add(1, 0, 0x1af4, 0x1044, 0));
    *rp1 = add(4, 0, 0x1b36, 0x000c, 0);
    make_bridge(*rp1);
    bar32(*rp1, 0, 0x1000, 0);
    rng_like(add_deep(*rp1, 0, 0, 0x1af4, 0x1044));
    *rp2 = add(5, 0, 0x1b36, 0x000c, 0);
    make_bridge(*rp2);
    bar32(*rp2, 0, 0x1000, 0);
    *pb = add_deep(*rp2, 0, 0, 0x1b36, 0x000e);
    make_bridge(*pb);
    bar64(*pb, 0, 0x100, 0);
    (*pb)->b3 = 1;
    (*pb)->d18 = 0x40000000;                                /* its fourth byte, to be kept */
    rng_like(add_deep(*pb, 1, 0, 0x1af4, 0x1044));
    struct mfunc *t = add_deep(*pb, 2, 0, 0x1b36, 0x0005);
    bar32(t, 0, 0x200000, 1);                              /* 2 MiB, 32-bit prefetchable */
    *rp3 = add(6, 0, 0x1b36, 0x000c, 0);
    make_bridge(*rp3);
    (*rp3)->d18 = 0x00050100;                              /* stale: secondary 1, subordinate 5 */
}

static void test_bridges(void) {
    struct mfunc *rp1, *rp2, *pb, *rp3;
    build_tree(&rp1, &rp2, &pb, &rp3);
    struct pci_func f[PCI_MAX_FUNCS];
    int n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    CHECK(n == 8);
    int i1 = find(f, n, PCI_BDF(0, 4, 0)), i2 = find(f, n, PCI_BDF(0, 5, 0)), i3 = find(f, n, PCI_BDF(0, 6, 0));
    int c1 = find(f, n, PCI_BDF(1, 0, 0)), ipb = find(f, n, PCI_BDF(2, 0, 0));
    int d1 = find(f, n, PCI_BDF(3, 1, 0)), d2 = find(f, n, PCI_BDF(3, 2, 0)), r0 = find(f, n, PCI_BDF(0, 1, 0));
    CHECK(i1 >= 0 && i2 >= 0 && i3 >= 0 && c1 >= 0 && ipb >= 0 && d1 >= 0 && d2 >= 0 && r0 >= 0);
    if (i1 < 0 || i2 < 0 || i3 < 0 || c1 < 0 || ipb < 0 || d1 < 0 || d2 < 0 || r0 < 0) return;
    /* Depth first: 00:04.0 -> 1, 00:05.0 -> 2 with its PCI bridge -> 3, 00:06.0 -> 4. */
    CHECK(f[i1].sec == 1 && f[i1].sub == 1 && sec_of(rp1) == 1 && sub_of(rp1) == 1 && (rp1->d18 & 0xff) == 0);
    CHECK(f[i2].sec == 2 && f[i2].sub == 3 && sec_of(rp2) == 2 && sub_of(rp2) == 3);
    CHECK(f[ipb].sec == 3 && f[ipb].sub == 3 && sec_of(pb) == 3 && (pb->d18 & 0xff) == 2);
    CHECK(pb->d18 >> 24 == 0x40);
    CHECK(f[i3].sec == 4 && f[i3].sub == 4 && sec_of(rp3) == 4 && sub_of(rp3) == 4);
    /* Who sits behind whom (up = 1 + the bridge's index); parents first. */
    CHECK(f[r0].up == 0 && f[i1].up == 0 && f[i2].up == 0 && f[i3].up == 0);
    CHECK(f[c1].up == i1 + 1 && f[ipb].up == i2 + 1 && f[d1].up == ipb + 1 && f[d2].up == ipb + 1);
    for (int i = 0; i < n; i++) CHECK(f[i].up <= i);
    CHECK(f[i1].hdr_type == 1 && f[c1].hdr_type == 0);

    for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
    CHECK(f[i1].bar[0].kind == PCI_BAR_MEM32 && f[i1].bar[0].size == 0x1000);
    CHECK(f[ipb].bar[0].kind == PCI_BAR_MEM64 && f[ipb].bar[0].size == 0x100);
    CHECK(f[i1].win_cap[0] == 1 && f[i1].win_cap[1] == 2);
    struct pci_alloc a;
    pci_alloc_init(&a, qemu_w, 3);
    CHECK(pci_assign(&a, f, n) == 0);
    /* 00:04.0: a 1 MiB memory window for the 4 KiB BAR, a 1 MiB 64-bit
     * prefetchable one for the 16 KiB BAR. */
    CHECK(f[i1].win[0].placed && f[i1].win[0].kind == PCI_BAR_MEM32 && f[i1].win[0].size == 0x100000);
    CHECK(f[i1].win[1].placed && f[i1].win[1].kind == PCI_BAR_MEM64 && f[i1].win[1].prefetch &&
          f[i1].win[1].size == 0x100000 && f[i1].win[1].pci >= 0x8000000000ull);
    CHECK(inside(&f[c1].bar[1], f[i1].win[0].pci, f[i1].win[0].pci + f[i1].win[0].size - 1));
    CHECK(inside(&f[c1].bar[4], f[i1].win[1].pci, f[i1].win[1].pci + f[i1].win[1].size - 1));
    CHECK(f[c1].bar[1].cpu == f[c1].bar[1].pci && f[c1].bar[4].cpu == f[c1].bar[4].pci);
    /* 00:05.0: the PCI bridge's 64-bit non-prefetchable BAR goes in the
     * memory window (32-bit); the 32-bit prefetchable BAR makes the
     * prefetchable windows 32-bit, below 4 GiB. */
    CHECK(inside(&f[ipb].bar[0], f[i2].win[0].pci, f[i2].win[0].pci + f[i2].win[0].size - 1));
    CHECK(f[ipb].win[1].kind == PCI_BAR_MEM32 && f[ipb].win[1].prefetch && f[ipb].win[1].size == 0x300000);
    CHECK(f[i2].win[1].kind == PCI_BAR_MEM32 && f[i2].win[1].pci + f[i2].win[1].size <= 0x100000000ull);
    CHECK(inside(&f[d2].bar[0], f[ipb].win[1].pci, f[ipb].win[1].pci + f[ipb].win[1].size - 1));
    CHECK(inside(&f[d1].bar[4], f[ipb].win[1].pci, f[ipb].win[1].pci + f[ipb].win[1].size - 1));
    CHECK(inside(&f[ipb].win[1], f[i2].win[1].pci, f[i2].win[1].pci + f[i2].win[1].size - 1));
    CHECK(inside(&f[ipb].win[0], f[i2].win[0].pci, f[i2].win[0].pci + f[i2].win[0].size - 1));
    CHECK(f[d2].bar[0].pci % 0x200000 == 0);
    /* 00:06.0: nothing behind it, no windows. */
    CHECK(f[i3].win[0].size == 0 && f[i3].win[1].size == 0 && !f[i3].win[0].placed);

    int on = 0;
    for (int i = 0; i < n; i++) on += pci_program(&cfg, &f[i]);
    CHECK(on == n);
    uint64_t lo, hi;
    np_window(rp1, &lo, &hi);
    CHECK(lo == f[i1].win[0].pci && hi == f[i1].win[0].pci + 0xfffff);
    pf_window(rp1, &lo, &hi);
    CHECK(lo == f[i1].win[1].pci && hi == f[i1].win[1].pci + 0xfffff);
    pf_window(pb, &lo, &hi);
    CHECK(lo == f[ipb].win[1].pci && hi == f[ipb].win[1].pci + 0x2fffff);
    np_window(rp3, &lo, &hi);
    CHECK(lo > hi);                                         /* closed */
    pf_window(rp3, &lo, &hi);
    CHECK(lo > hi);
    CHECK((rp1->d1c & 0xf0) > (rp1->d1c >> 8 & 0xf0));      /* I/O window closed */
    CHECK((rp1->cmd & PCI_CMD_MEMORY) && !(rp1->cmd & PCI_CMD_IO) && (pb->cmd & PCI_CMD_MEMORY));
    CHECK(bar_reg(rp1, 0, 0) == f[i1].bar[0].pci && bar_reg(pb, 0, 1) == f[ipb].bar[0].pci);
    CHECK(bar_reg(behind(pb, 2, 0), 0, 0) == f[d2].bar[0].pci);
    CHECK(forwards(rp2, f[d2].bar[0].pci, f[d2].bar[0].pci + 0x1fffff) &&
          forwards(pb, f[d2].bar[0].pci, f[d2].bar[0].pci + 0x1fffff));

    /* A host window whose CPU and bus addresses differ: what is behind a
     * bridge gets the same offset. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
    const struct fdt_pci_window moved[1] = { { FDT_PCI_MEM32, 0, 0x40000000, 0x7000000000ull, 0x10000000 } };
    pci_alloc_init(&a, moved, 1);
    CHECK(pci_assign(&a, f, n) == 0);
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 6; b++)
            if (f[i].bar[b].placed) CHECK(f[i].bar[b].cpu == f[i].bar[b].pci - 0x40000000 + 0x7000000000ull);

    /* Buses run out: only buses 0-2. 00:05.0's PCI bridge gets none, so
     * nothing behind it is found; 00:06.0 gets none either. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    n = pci_enumerate(&cfg, 0, 2, f, PCI_MAX_FUNCS);
    CHECK(n == 6);
    ipb = find(f, n, PCI_BDF(2, 0, 0));
    i3 = find(f, n, PCI_BDF(0, 6, 0));
    CHECK(ipb >= 0 && i3 >= 0);
    if (ipb < 0 || i3 < 0) return;
    CHECK(f[ipb].sec == 0 && f[ipb].sub == 0 && sec_of(pb) == 0 && sub_of(pb) == 0);
    CHECK(f[i3].sec == 0 && sec_of(rp3) == 0 && sub_of(rp3) == 0);   /* stale numbers cleared */
    CHECK(find(f, n, PCI_BDF(3, 1, 0)) < 0);
    /* A first bus other than 0 numbers from there. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    CHECK(pci_enumerate(&cfg, 0, 0, f, PCI_MAX_FUNCS) == 4);   /* no bus for any bridge */
    CHECK(sec_of(rp1) == 0 && sec_of(rp2) == 0);

    /* Capacity: the array fills up; nothing is written past it. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    struct pci_func g[4];
    memset(g, 0xa5, sizeof g);
    CHECK(pci_enumerate(&cfg, 0, 255, g, 3) == 3);
    CHECK(g[3].bdf == 0xa5a5a5a5u);
    CHECK(sec_of(rp3) == 0 && sub_of(rp3) == 0);           /* not stored, but its stale numbers cleared */
    CHECK(sec_of(rp1) == 1);
    CHECK(pci_enumerate(&cfg, 0, 255, g, 0) == 0);

    /* A bridge stuck with numbers that claim buses: nobody else on that bus
     * gets numbers (they would clash). */
    build_tree(&rp1, &rp2, &pb, &rp3);
    rp3->bus_ro = 1;                                       /* stuck at secondary 1, subordinate 5 */
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    CHECK(n == 4 && sec_of(rp1) == 0 && sec_of(rp2) == 0);
    for (int i = 0; i < n; i++) CHECK(f[i].sec == 0);
    /* A bridge without a memory window: nothing non-prefetchable behind it
     * is placed; a 64-bit BAR in a bridge's last BAR is bad. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    rp1->no_mem = 1;
    rp3->ro[0] = 0; rp3->amask[0] = 0; rp3->bar[0] = 0;
    rp3->ro[1] = 4; rp3->amask[1] = 0xfffff000; rp3->bar[1] = 4;
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
    i1 = find(f, n, PCI_BDF(0, 4, 0));
    c1 = find(f, n, PCI_BDF(1, 0, 0));
    i3 = find(f, n, PCI_BDF(0, 6, 0));
    CHECK(i1 >= 0 && c1 >= 0 && i3 >= 0);
    if (i1 < 0 || c1 < 0 || i3 < 0) return;
    CHECK(f[i1].win_cap[0] == 0 && f[i3].bar[1].kind == PCI_BAR_BAD);
    pci_alloc_init(&a, qemu_w, 3);
    pci_assign(&a, f, n);
    CHECK(!f[c1].bar[1].placed && f[c1].bar[4].placed && f[i1].win[0].kind == PCI_BAR_NONE);
    CHECK(pci_program(&cfg, &f[c1]) == 0 && pci_program(&cfg, &f[i3]) == 0);

    /* A bridge without a prefetchable window: prefetchable BARs behind it go
     * in its memory window. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    rp1->no_pf = 1;
    rp1->d24 = 0;
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
    i1 = find(f, n, PCI_BDF(0, 4, 0));
    c1 = find(f, n, PCI_BDF(1, 0, 0));
    CHECK(i1 >= 0 && c1 >= 0);
    if (i1 < 0 || c1 < 0) return;
    CHECK(f[i1].win_cap[1] == 0);
    pci_alloc_init(&a, qemu_w, 3);
    CHECK(pci_assign(&a, f, n) == 0);
    CHECK(inside(&f[c1].bar[4], f[i1].win[0].pci, f[i1].win[0].pci + f[i1].win[0].size - 1));
    CHECK(f[i1].win[1].kind == PCI_BAR_NONE);

    /* Alignment inside a window: a 5 MiB window aligned to 4 MiB, then a
     * 2 MiB BAR beside it, behind the same bridge. */
    reset_model();
    {
        struct mfunc *p = add(4, 0, 0x1b36, 0x000c, 0);
        make_bridge(p);
        struct mfunc *q = add_deep(p, 0, 0, 0x1b36, 0x000e);
        make_bridge(q);
        bar64(q, 0, 0x200000, 1);                          /* the bridge's own 2 MiB prefetchable BAR */
        struct mfunc *e = add_deep(q, 1, 0, 0x1234, 0x0001);
        bar64(e, 0, 0x400000, 1);
        bar64(e, 2, 0x100000, 1);
        n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
        for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
        pci_alloc_init(&a, qemu_w, 3);
        CHECK(pci_assign(&a, f, n) == 0);
        int iq = find(f, n, PCI_BDF(1, 0, 0));
        CHECK(iq >= 0);
        if (iq < 0) return;
        CHECK(f[iq].win[1].size == 0x500000 && f[iq].win[1].align == 0x400000);
        CHECK(f[iq].bar[0].placed && f[iq].bar[0].pci % 0x200000 == 0);
        CHECK(f[iq].win[1].pci % 0x400000 == 0);
    }
    /* A window that would wrap: two 2^63 BARs behind a bridge. */
    reset_model();
    {
        struct mfunc *p = add(4, 0, 0x1b36, 0x000c, 0);
        make_bridge(p);
        struct mfunc *e = add_deep(p, 0, 0, 0x1234, 0x0001);
        bar64(e, 0, 1ull << 63, 1);
        bar64(e, 2, 1ull << 63, 1);
        n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
        for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
        pci_alloc_init(&a, qemu_w, 3);
        CHECK(pci_assign(&a, f, n) == 2);
        CHECK(f[0].win[1].kind == PCI_BAR_BAD && !f[0].win[1].placed);
    }
    /* Header type 2: no BARs, never decoding. A broken `up` (pointing
     * forward, or at a function that isn't a bridge): never placed. */
    reset_model();
    {
        struct mfunc *t = add(3, 0, 0x1234, 0x0002, 0);
        t->hdr = 2;
        bar32(t, 0, 0x1000, 0);
        rng_like(add(5, 0, 0x1af4, 0x1044, 0));
        rng_like(add(6, 0, 0x1af4, 0x1044, 0));
        n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
        CHECK(n == 3);
        for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
        CHECK(f[0].bar[0].kind == PCI_BAR_NONE);
        f[1].up = 3;                                       /* forward */
        f[2].up = 1;                                       /* at the type 2 function */
        pci_alloc_init(&a, qemu_w, 3);
        CHECK(pci_assign(&a, f, n) == 4);
        CHECK(pci_program(&cfg, &f[0]) == 0 && pci_program(&cfg, &f[1]) == 0);
    }

    /* An `up` pointing forward at a real bridge: never placed. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
    r0 = find(f, n, PCI_BDF(0, 1, 0));
    i1 = find(f, n, PCI_BDF(0, 4, 0));
    CHECK(r0 >= 0 && i1 > r0);
    if (r0 < 0 || i1 <= r0) return;
    f[r0].up = (uint16_t)(i1 + 1);
    pci_alloc_init(&a, qemu_w, 3);
    pci_assign(&a, f, n);
    CHECK(!f[r0].bar[1].placed && !f[r0].bar[4].placed);

    /* A bridge whose bus numbers don't stick is not walked. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    rp1->bus_ro = 1;
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    i1 = find(f, n, PCI_BDF(0, 4, 0));
    CHECK(n == 7 && i1 >= 0 && f[i1].sec == 0);
    CHECK(find(f, n, PCI_BDF(1, 0, 0)) >= 0 && f[find(f, n, PCI_BDF(1, 0, 0))].up == find(f, n, PCI_BDF(0, 5, 0)) + 1);

    /* A bridge whose own BAR finds no room stays off, and so does everything
     * behind it: its windows are closed. Only 2 MiB of 32-bit space and no
     * 64-bit window. */
    build_tree(&rp1, &rp2, &pb, &rp3);
    bar32(rp1, 0, 0x1000000, 0);                           /* 16 MiB: bigger than the window */
    n = pci_enumerate(&cfg, 0, 255, f, PCI_MAX_FUNCS);
    for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
    const struct fdt_pci_window small[1] = { { FDT_PCI_MEM32, 0, 0x10000000, 0x10000000, 0x800000 } };
    pci_alloc_init(&a, small, 1);
    pci_assign(&a, f, n);
    i1 = find(f, n, PCI_BDF(0, 4, 0));
    c1 = find(f, n, PCI_BDF(1, 0, 0));
    CHECK(i1 >= 0 && c1 >= 0);
    if (i1 < 0 || c1 < 0) return;
    CHECK(!f[i1].bar[0].placed && !f[c1].bar[1].placed && !f[c1].bar[4].placed);
    CHECK(pci_program(&cfg, &f[i1]) == 0 && pci_program(&cfg, &f[c1]) == 0);
    np_window(rp1, &lo, &hi);
    CHECK(lo > hi);
    CHECK(!(rp1->cmd & PCI_CMD_MEMORY));
}

/* Random trees of bridges with random registers: enumeration ends, finds
 * each function once, numbers buses so ranges nest and don't overlap;
 * every placed BAR lies inside its bridges' windows, windows nest, and the
 * registers say so. */
static void rand_func(struct mfunc *m) {
    m->status = (uint16_t)rand();
    m->cmd = (uint16_t)rand() & 0x0507;
    for (int i = 0; i < 6; i++) {
        m->ro[i] = (uint32_t)rand() & 0xf;
        int sh = 4 + rand() % 26;
        m->amask[i] = rand() % 4 ? 0 : rand() % 8 ? (~0u << sh) & ~0xfu : (uint32_t)rand();
        m->bar[i] = ((uint32_t)rand() & m->amask[i]) | m->ro[i];
    }
    if (rand() % 3 == 0) {
        m->hdr = 1;
        m->pf64 = rand() % 2;
        m->no_pf = rand() % 5 == 0;
        m->no_mem = rand() % 10 == 0;
        m->bus_ro = rand() % 20 == 0;
    }
    m->b3 = rand() % 2;
    m->d18 = (uint32_t)rand() & (m->b3 ? 0xffffffffu : 0x00ffffffu);   /* stale bus numbers */
    if (m->bus_ro) {                                       /* stuck: at 0, or (once a round) claiming a range */
        static int stuck_round = -1;
        extern int fuzz_round;
        if (stuck_round != fuzz_round && rand() % 2) { stuck_round = fuzz_round; m->d18 = 0x00080400; }
        else m->d18 = 0;
    }
    m->d20 = m->no_mem ? 0 : (uint32_t)rand() & 0xfff0fff0u;
    m->d24 = m->no_pf ? 0 : ((uint32_t)rand() & 0xfff0fff0u) | (m->pf64 ? 0x00010001u : 0);
    m->d28 = m->pf64 ? (uint32_t)rand() : 0;
    m->d2c = m->pf64 ? (uint32_t)rand() : 0;
}

int fuzz_round;
static void test_bridge_fuzz(void) {
    srand(2028);
    for (int round = 0; round < 20000; round++) {
        fuzz_round = round;
        reset_model();
        struct mfunc *nodes[96];
        int nn = 0;
        for (int d = 0; d < 32; d++) {
            if (rand() % 4) continue;
            struct mfunc *m = add(d, 0, 0x1af4, (uint16_t)rand(), 0);
            rand_func(m);
            nodes[nn++] = m;
        }
        int extra = rand() % 8 ? 40 : 90;                  /* sometimes past PCI_MAX_FUNCS */
        for (int k = 0; k < extra && nn && nn < 96; k++) {
            struct mfunc *up = nodes[rand() % nn];
            if (!is_br(up) || ndeep >= 96) continue;
            int dev = rand() % 4, fn = rand() % 2 ? 0 : rand() % 8;
            if (behind(up, (uint32_t)dev, (uint32_t)fn)) continue;
            struct mfunc *m = add_deep(up, dev, fn, 0x1af4, (uint16_t)rand());
            rand_func(m);
            if (fn == 0 && rand() % 3 == 0) m->hdr |= PCI_HDR_MULTI;
            nodes[nn++] = m;
        }
        uint32_t snap[96 + 256][6], snap18[96 + 256];
        for (int x = 0; x < 256 + ndeep; x++) {
            struct mfunc *m = x < 256 ? &model[x / 8][x % 8] : &deep[x - 256];
            memcpy(snap[x], m->bar, sizeof snap[x]);
            snap18[x] = m->d18;
        }
        uint32_t last = rand() % 4 ? 255 : (uint32_t)rand() % 8;
        struct pci_func f[PCI_MAX_FUNCS];
        int max = rand() % 5 ? PCI_MAX_FUNCS : rand() % PCI_MAX_FUNCS;
        int n = pci_enumerate(&cfg, 0, last, f, max);
        CHECK(n >= 0 && n <= max);
        for (int x = 0; x < 256 + ndeep; x++) {                 /* only bridges' bus numbers change */
            struct mfunc *m = x < 256 ? &model[x / 8][x % 8] : &deep[x - 256];
            CHECK(!memcmp(snap[x], m->bar, sizeof snap[x]));
            if (is_br(m)) CHECK(m->d18 >> 24 == snap18[x] >> 24);
            else CHECK(m->d18 == snap18[x]);
        }
        struct mfunc *who[PCI_MAX_FUNCS];
        for (int i = 0; i < n; i++) {
            who[i] = at(f[i].bdf);
            CHECK(who[i] != NULL);                               /* found where it is */
            if (!who[i]) return;
            for (int j = 0; j < i; j++) CHECK(who[j] != who[i]);  /* once */
            CHECK(f[i].up <= i);
            if (f[i].up) {
                const struct pci_func *b = &f[f[i].up - 1];
                CHECK(b->hdr_type == 1 && b->sec && PCI_BUS(f[i].bdf) == b->sec);
                CHECK(who[i]->upb == who[f[i].up - 1]);
            } else {
                CHECK(PCI_BUS(f[i].bdf) == 0 && who[i]->upb == NULL);
            }
            if (f[i].hdr_type == 1 && f[i].sec) {
                CHECK(PCI_BUS(f[i].bdf) < f[i].sec && f[i].sec <= f[i].sub && f[i].sub <= last);
                CHECK(sec_of(who[i]) == f[i].sec && sub_of(who[i]) == f[i].sub);
                for (int j = 0; j < i; j++)                     /* sibling ranges apart */
                    if (f[j].hdr_type == 1 && f[j].sec && f[j].up == f[i].up)
                        CHECK(f[j].sub < f[i].sec || f[i].sub < f[j].sec);
                if (f[i].up) CHECK(f[f[i].up - 1].sec < f[i].sec && f[i].sub <= f[f[i].up - 1].sub);
            }
        }
        /* With room and buses enough, every function behind a numbered
         * bridge is found. */
        if (n < max && last == 255)
            for (int x = 0; x < ndeep; x++) {
                int up = -1;
                for (int i = 0; i < n; i++) if (who[i] == deep[x].upb) up = i;
                if (up < 0 || !f[up].sec) continue;
                int found = 0;
                for (int i = 0; i < n; i++) found |= who[i] == &deep[x];
                int f0 = 0;                                     /* function 0 says more, or it is 0 */
                struct mfunc *z = behind(deep[x].upb, (uint32_t)deep[x].dev, 0);
                f0 = deep[x].fn == 0 || (z && (z->hdr & PCI_HDR_MULTI));
                if (z && f0) CHECK(found);
            }
        for (int i = 0; i < n; i++) pci_size_bars(&cfg, &f[i]);
        struct pci_alloc a;
        pci_alloc_init(&a, qemu_w, 3);
        pci_assign(&a, f, n);
        int on[PCI_MAX_FUNCS];
        for (int i = 0; i < n; i++) {
            on[i] = pci_program(&cfg, &f[i]);
            CHECK(!!(who[i]->cmd & PCI_CMD_MEMORY) == on[i] && !(who[i]->cmd & PCI_CMD_IO));
            CHECK(who[i]->cmd & PCI_CMD_INTX_OFF);
            if (on[i] && f[i].up) CHECK(on[f[i].up - 1]);       /* never on behind a bridge that is off */
        }
        /* Every BAR of a decoding function is forwarded by every bridge
         * above it, by their registers. */
        for (int i = 0; i < n; i++) {
            if (!on[i]) continue;
            for (int b = 0; b < 6; b++) {
                const struct pci_bar *bar = &f[i].bar[b];
                if (!bar->placed) continue;
                for (int j = f[i].up; j; j = f[j - 1].up) CHECK(forwards(who[j - 1], bar->pci, bar->pci + bar->size - 1));
            }
        }
        /* Every placed BAR and window: in a host window, aligned, and inside
         * each window above it that it went through. */
        for (int i = 0; i < n; i++) {
            for (int b = 0; b < 8; b++) {
                const struct pci_bar *bar = b < 6 ? &f[i].bar[b] : &f[i].win[b - 6];
                if (!bar->placed) continue;
                uint64_t al = b < 6 ? bar->size : 0x100000;
                CHECK(bar->size && bar->pci % al == 0);
                int in = 0;
                for (int w = 1; w < 3; w++)
                    in |= bar->pci >= qemu_w[w].pci && bar->pci + bar->size <= qemu_w[w].pci + qemu_w[w].size;
                CHECK(in);
                if (bar->kind == PCI_BAR_MEM32) CHECK(bar->pci + bar->size <= 0x100000000ull);
                if (f[i].up) {
                    const struct pci_func *p = &f[f[i].up - 1];
                    int ok = inside(bar, p->win[0].pci, p->win[0].pci + p->win[0].size - 1) ||
                             inside(bar, p->win[1].pci, p->win[1].pci + p->win[1].size - 1);
                    CHECK(ok && (p->win[0].placed || p->win[1].placed));
                    if (bar->prefetch == 0 && b < 6) CHECK(inside(bar, p->win[0].pci, p->win[0].pci + p->win[0].size - 1));
                }
            }
            if (f[i].hdr_type == 1 && on[i]) {                  /* the registers say what was placed */
                uint64_t lo, hi;
                np_window(who[i], &lo, &hi);
                if (f[i].win[0].placed) CHECK(lo == f[i].win[0].pci && hi == f[i].win[0].pci + f[i].win[0].size - 1);
                else if (!who[i]->no_mem) CHECK(lo > hi);
                if (!who[i]->no_pf) {
                    pf_window(who[i], &lo, &hi);
                    if (f[i].win[1].placed) {
                        if (who[i]->pf64) CHECK(lo == f[i].win[1].pci && hi == f[i].win[1].pci + f[i].win[1].size - 1);
                        else CHECK((uint32_t)lo == (uint32_t)f[i].win[1].pci);
                    } else if (who[i]->pf64) CHECK(lo > hi);
                    else CHECK((lo & 0xffffffffu) > (hi & 0xffffffffu));
                }
            }
            if (f[i].hdr_type == 1 && !on[i]) {                  /* off: closed */
                uint64_t lo, hi;
                if (!who[i]->no_mem) { np_window(who[i], &lo, &hi); CHECK(lo > hi); }
                if (!who[i]->no_pf) {
                    pf_window(who[i], &lo, &hi);
                    CHECK(who[i]->pf64 ? lo > hi : (lo & 0xffffffffu) > (hi & 0xffffffffu));
                }
            }
        }
        /* No two placed endpoint BARs overlap; nor two windows of siblings. */
        for (int i = 0; i < n; i++)
            for (int b = 0; b < 8; b++) {
                const struct pci_bar *x = b < 6 ? &f[i].bar[b] : &f[i].win[b - 6];
                if (!x->placed) continue;
                for (int j = i; j < n; j++)
                    for (int c = j == i ? b + 1 : 0; c < 8; c++) {
                        const struct pci_bar *y = c < 6 ? &f[j].bar[c] : &f[j].win[c - 6];
                        if (!y->placed) continue;
                        int nested = (c >= 6 && inside(x, y->pci, y->pci + y->size - 1)) ||
                                     (b >= 6 && inside(y, x->pci, x->pci + x->size - 1));
                        if (!nested) CHECK(x->pci + x->size <= y->pci || y->pci + y->size <= x->pci);
                    }
            }
    }
}

/* ---- INTx through bridges (P3) ---- */

static struct pci_func pf(uint32_t bdf, int hdr, int pin, int up) {
    struct pci_func f;
    memset(&f, 0, sizeof f);
    f.bdf = bdf;
    f.hdr_type = (uint8_t)hdr;
    f.pin = (uint8_t)pin;
    f.up = (uint16_t)up;
    return f;
}

static void test_intx_route(void) {
    /* The tree of boot case intx-observe. */
    struct pci_func f[16];
    int n = 0;
    f[n++] = pf(PCI_BDF(0, 2, 0), 0, 1, 0);                 /* 0 */
    f[n++] = pf(PCI_BDF(0, 4, 0), 1, 0, 0);                 /* 1: root port */
    f[n++] = pf(PCI_BDF(1, 0, 0), 0, 1, 2);                 /* 2 */
    f[n++] = pf(PCI_BDF(0, 5, 0), 1, 0, 0);                 /* 3: root port */
    f[n++] = pf(PCI_BDF(2, 0, 0), 1, 1, 4);                 /* 4: PCI bridge */
    for (int s = 1; s <= 5; s++) f[n++] = pf(PCI_BDF(3, s, 0), 0, 1, 5);   /* 5-9 */
    f[n++] = pf(PCI_BDF(3, 3, 1), 0, 2, 5);                 /* 10: function 1, pin B */
    f[n++] = pf(PCI_BDF(3, 1, 0), 0, 4, 5);                 /* 11: pin D at slot 1 */
    int top = -1;
    uint8_t pin = 0;
    CHECK(pci_intx_route(f, n, 0, &top, &pin) == 0 && top == 0 && pin == 1);
    CHECK(pci_intx_route(f, n, 2, &top, &pin) == 0 && top == 1 && pin == 1);
    static const uint8_t want[5] = { 2, 3, 4, 1, 2 };       /* observed: slots 1-5 -> B C D A B */
    for (int s = 1; s <= 5; s++) {
        top = -1;
        CHECK(pci_intx_route(f, n, 4 + s, &top, &pin) == 0 && top == 3 && pin == want[s - 1]);
    }
    CHECK(pci_intx_route(f, n, 10, &top, &pin) == 0 && top == 3 && pin == 1);   /* B at device 3 -> A */
    CHECK(pci_intx_route(f, n, 11, &top, &pin) == 0 && top == 3 && pin == 1);   /* D at device 1 -> A */
    CHECK(pci_intx_route(f, n, 4, &top, &pin) == 0 && top == 3 && pin == 1);    /* the PCI bridge's own pin */
    /* No pin, a bad pin, out of range. */
    CHECK(pci_intx_route(f, n, 1, &top, &pin) == -1);
    f[0].pin = 5;
    CHECK(pci_intx_route(f, n, 0, &top, &pin) == -1);
    f[0].pin = 1;
    f[n] = pf(PCI_BDF(0, 9, 0), 0, 1, 0);                   /* valid, but past n */
    CHECK(pci_intx_route(f, n, -1, &top, &pin) == -1 && pci_intx_route(f, n, n, &top, &pin) == -1);
    /* A broken `up`: forward, at itself, past the end, at a non-bridge. */
    f[2].up = 3;
    CHECK(pci_intx_route(f, n, 2, &top, &pin) == -1);
    f[2].up = 3 + 1;                                        /* index 3: a bridge, but later */
    CHECK(pci_intx_route(f, n, 2, &top, &pin) == -1);
    f[2].up = 2;
    CHECK(pci_intx_route(f, n, 2, &top, &pin) == 0 && top == 1);
    f[5].up = 6;                                            /* index 5: itself */
    CHECK(pci_intx_route(f, n, 5, &top, &pin) == -1);
    f[5].up = 100;
    CHECK(pci_intx_route(f, n, 5, &top, &pin) == -1);
    f[5].up = 1;                                            /* index 0: not a bridge */
    CHECK(pci_intx_route(f, n, 5, &top, &pin) == -1);
    f[5].up = 5;
    f[4].up = 5;                                            /* a bridge pointing at itself */
    CHECK(pci_intx_route(f, n, 5, &top, &pin) == -1);

    /* Random chains: a result is a first-bus function and a pin 1-4, and
     * it matches walking the chain by hand. */
    for (int round = 0; round < 20000; round++) {
        struct pci_func g[24];
        int m = 1 + rand() % 24;
        for (int k = 0; k < m; k++) {
            int up = rand() % 3 ? rand() % (k + 1) : rand() % 26;
            g[k] = pf(PCI_BDF(rand() % 4, rand() % 32, rand() % 8), rand() % 3, rand() % 6, up);
        }
        int k = rand() % m;
        if (pci_intx_route(g, m, k, &top, &pin) != 0) continue;
        CHECK(top >= 0 && top < m && g[top].up == 0 && pin >= 1 && pin <= 4);
        int p = g[k].pin, c = k;
        while (g[c].up) {
            p = (p - 1 + (int)PCI_DEV(g[c].bdf)) % 4 + 1;
            CHECK(g[c].up - 1 < c && g[g[c].up - 1].hdr_type == 1);
            c = g[c].up - 1;
        }
        CHECK(c == top && p == pin && g[k].pin >= 1 && g[k].pin <= 4);
    }
}

/* ---- virtio over PCI (P3) ---- */

/* One virtio capability at p in m: cfg_type, bar, offset, length, next;
 * notify ones get the multiplier too (cap_len 20). */
static void vcap(struct mfunc *m, uint32_t p, uint8_t type, uint8_t bar, uint32_t off, uint32_t len, uint8_t next,
                 uint32_t mult) {
    uint8_t *b = &m->bytes[p];
    memset(b, 0, 20);
    b[0] = VIRTIO_PCI_CAP_ID;
    b[1] = next;
    b[2] = type == VIRTIO_PCI_NOTIFY ? 20 : 16;
    b[3] = type;
    b[4] = bar;
    memcpy(b + 8, &off, 4);
    memcpy(b + 12, &len, 4);
    if (type == VIRTIO_PCI_NOTIFY) memcpy(b + 16, &mult, 4);
}

/* QEMU's layout (pci-enum saw it): everything in a 16 KiB BAR4, common at
 * 0, ISR 0x1000, device 0x2000, notify 0x3000 with multiplier 4. */
static struct mfunc *virtio_fn(struct pci_func *f) {
    memset(model, 0, sizeof model);
    struct mfunc *m = add(2, 0, 0x1af4, 0x1041, 0);
    m->status = PCI_STATUS_CAPS;
    m->bytes[0x34] = 0x40;
    vcap(m, 0x40, VIRTIO_PCI_COMMON, 4, 0x0000, 0x1000, 0x50, 0);
    vcap(m, 0x50, VIRTIO_PCI_ISR, 4, 0x1000, 0x1000, 0x60, 0);
    vcap(m, 0x60, VIRTIO_PCI_DEVICE, 4, 0x2000, 0x1000, 0x70, 0);
    vcap(m, 0x70, VIRTIO_PCI_NOTIFY, 4, 0x3000, 0x1000, 0x00, 4);
    memset(f, 0, sizeof *f);
    f->bdf = PCI_BDF(0, 2, 0);
    f->bar[4].kind = PCI_BAR_MEM64;
    f->bar[4].placed = 1;
    f->bar[4].size = 0x4000;
    return m;
}

static void test_virtio_pci(void) {
    /* Device types (4.1.2). */
    CHECK(virtio_pci_type(0x1af4, 0x1041) == 1 && virtio_pci_type(0x1af4, 0x1050) == 16);
    CHECK(virtio_pci_type(0x1af4, 0x1052) == 18 && virtio_pci_type(0x1af4, 0x107f) == 63);
    CHECK(virtio_pci_type(0x1af4, 0x1040) == 0 && virtio_pci_type(0x1af4, 0x1080) == 0);
    CHECK(virtio_pci_type(0x1af4, 0x1000) == 1 && virtio_pci_type(0x1af4, 0x1001) == 2);
    CHECK(virtio_pci_type(0x1af4, 0x1002) == 5 && virtio_pci_type(0x1af4, 0x1003) == 3);
    CHECK(virtio_pci_type(0x1af4, 0x1004) == 8 && virtio_pci_type(0x1af4, 0x1005) == 4);
    CHECK(virtio_pci_type(0x1af4, 0x1009) == 9);
    CHECK(virtio_pci_type(0x1af4, 0x1006) == 0 && virtio_pci_type(0x1af4, 0x103f) == 0);
    CHECK(virtio_pci_type(0x1af4, 0x0fff) == 0 && virtio_pci_type(0x1b36, 0x1041) == 0);

    struct pci_func f;
    struct virtio_pci_layout l;
    struct mfunc *m = virtio_fn(&f);
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0);
    CHECK(l.common.bar == 4 && l.common.off == 0 && l.common.len == 0x1000);
    CHECK(l.isr.bar == 4 && l.isr.off == 0x1000 && l.isr.len == 0x1000);
    CHECK(l.device.bar == 4 && l.device.off == 0x2000 && l.has_device);
    CHECK(l.notify.bar == 4 && l.notify.off == 0x3000 && l.notify_mult == 4);
    uint32_t at = 0;
    CHECK(virtio_pci_notify_at(&l, 0, &at) == 0 && at == 0x3000);
    CHECK(virtio_pci_notify_at(&l, 1, &at) == 0 && at == 0x3004);
    CHECK(virtio_pci_notify_at(&l, 1023, &at) == 0 && at == 0x3ffc);    /* the last 2 bytes fit */
    CHECK(virtio_pci_notify_at(&l, 1024, &at) == -1);
    CHECK(virtio_pci_notify_at(&l, 0xffff, &at) == -1);
    CHECK(virtio_pci_notify_at(&l, 0x4000, &at) == -1);     /* 0x10000: not cut to 16 bits */
    l.notify_mult = 0;
    CHECK(virtio_pci_notify_at(&l, 0xffff, &at) == 0 && at == 0x3000);  /* one address for all */
    l.notify.len = 1;
    CHECK(virtio_pci_notify_at(&l, 0, &at) == -1);

    /* No device structure: still usable. */
    m = virtio_fn(&f);
    m->bytes[0x63] = 9;                                     /* an unknown type: ignored */
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && !l.has_device);
    m->bytes[0x63] = 5;                                     /* PCI configuration access: ignored */
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && !l.has_device);
    /* Each required one missing. */
    for (uint32_t p = 0x40; p <= 0x70; p += 0x10) {
        m = virtio_fn(&f);
        if (p == 0x60) continue;
        m->bytes[p + 3] = 7;
        CHECK(virtio_pci_find(&cfg, &f, &l) == -1);
    }
    /* Not a vendor capability: not read. */
    m = virtio_fn(&f);
    m->bytes[0x50] = 0x11;
    CHECK(virtio_pci_find(&cfg, &f, &l) == -1);

    /* Unusable first instances are passed over for a later one. Each case:
     * break the first common structure, add a good one at 0x80. */
    for (int k = 0; k < 10; k++) {
        m = virtio_fn(&f);
        m->bytes[0x71] = 0x90;
        vcap(m, 0x90, VIRTIO_PCI_COMMON, 4, 0x0800, 0x100, 0, 0);
        uint8_t *c = &m->bytes[0x40];
        uint32_t v;
        switch (k) {
        case 0: c[4] = 6; break;                            /* no BAR 6 */
        case 1: c[4] = 2; break;                            /* BAR2 isn't there */
        case 2: c[2] = 15; break;                           /* cap_len too short */
        case 3: v = 0x3f80; memcpy(c + 8, &v, 4); v = 0x100; memcpy(c + 12, &v, 4); break;   /* past the BAR */
        case 4: v = 0xffffff00u; memcpy(c + 8, &v, 4); v = 0x200; memcpy(c + 12, &v, 4); break;   /* wraps */
        case 5: v = 2; memcpy(c + 8, &v, 4); break;         /* not 4-aligned */
        case 6: v = VPC_MIN_LEN - 1; memcpy(c + 12, &v, 4); break;   /* too short for what we use */
        case 7: f.bar[4].placed = 0; c[4] = 4;              /* the BAR isn't placed: neither is usable */
            CHECK(virtio_pci_find(&cfg, &f, &l) == -1);
            continue;
        case 9: v = 0x3fc8; memcpy(c + 8, &v, 4); v = VPC_MIN_LEN + 1; memcpy(c + 12, &v, 4); break;   /* one byte past the BAR */
        case 8: f.bar[4].kind = PCI_BAR_IO;                 /* an I/O BAR */
            CHECK(virtio_pci_find(&cfg, &f, &l) == -1);
            continue;
        }
        CHECK(virtio_pci_find(&cfg, &f, &l) == 0);
        CHECK(l.common.off == 0x0800 && l.common.len == 0x100);
    }
    /* Two good common structures: the first wins. */
    m = virtio_fn(&f);
    m->bytes[0x71] = 0x90;
    vcap(m, 0x90, VIRTIO_PCI_COMMON, 4, 0x0800, 0x100, 0, 0);
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && l.common.off == 0);
    /* Exactly to the end of the BAR is fine. */
    m = virtio_fn(&f);
    {
        uint32_t v = 0x3fc8, len = VPC_MIN_LEN;
        memcpy(&m->bytes[0x48], &v, 4);
        memcpy(&m->bytes[0x4c], &len, 4);
    }
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && l.common.off == 0x3fc8);
    /* Notify: odd offset, short cap_len, bad multipliers. */
    for (int k = 0; k < 6; k++) {
        m = virtio_fn(&f);
        m->bytes[0x71] = 0x90;
        vcap(m, 0x90, VIRTIO_PCI_NOTIFY, 4, 0x3800, 0x100, 0, 2);
        uint8_t *c = &m->bytes[0x70];
        uint32_t v;
        switch (k) {
        case 0: v = 0x3001; memcpy(c + 8, &v, 4); v = 0x100; memcpy(c + 12, &v, 4); break;
        case 1: c[2] = 19; break;
        case 2: v = 3; memcpy(c + 16, &v, 4); break;
        case 3: v = 1; memcpy(c + 16, &v, 4); break;        /* odd: not an even power of two */
        case 4: v = 6; memcpy(c + 16, &v, 4); break;
        case 5: v = 1; memcpy(c + 12, &v, 4); break;        /* no room for one 2-byte write */
        }
        CHECK(virtio_pci_find(&cfg, &f, &l) == 0);
        CHECK(l.notify.off == 0x3800 && l.notify_mult == 2);
    }
    m = virtio_fn(&f);
    {
        uint32_t v = 0;
        memcpy(&m->bytes[0x70 + 16], &v, 4);
    }
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && l.notify_mult == 0);
    m = virtio_fn(&f);
    {
        uint32_t v = 0x3002;                                /* 2-aligned is enough */
        memcpy(&m->bytes[0x78], &v, 4);
        v = 2;
        memcpy(&m->bytes[0x7c], &v, 4);
    }
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && l.notify.off == 0x3002);
    /* ISR: no alignment rule; length 0 is unusable. A device structure that
     * isn't 4-aligned is not used. */
    m = virtio_fn(&f);
    {
        uint32_t v = 0x1003;
        memcpy(&m->bytes[0x58], &v, 4);
        v = 0x2002;
        memcpy(&m->bytes[0x68], &v, 4);
    }
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && l.isr.off == 0x1003 && !l.has_device);
    m = virtio_fn(&f);
    {
        uint32_t v = 0;
        memcpy(&m->bytes[0x5c], &v, 4);
    }
    CHECK(virtio_pci_find(&cfg, &f, &l) == -1);
    /* A capability whose 16 bytes run past 0xff: not read (its offset and
     * length would come from extended space). */
    m = virtio_fn(&f);
    m->bytes[0x71] = 0xf8;
    m->bytes[0xf8] = VIRTIO_PCI_CAP_ID;
    m->bytes[0xfa] = 16;
    m->bytes[0xfb] = VIRTIO_PCI_DEVICE;
    m->bytes[0xfc] = 4;
    m->bytes[0x101] = 0x20;                                 /* offset 0x2000 */
    m->bytes[0x105] = 0x01;                                 /* length 0x100 */
    m->bytes[0x63] = 9;
    CHECK(virtio_pci_find(&cfg, &f, &l) == 0 && !l.has_device);

    /* Random capability bytes: whatever is found lies inside its BAR with
     * the alignment and length rules kept. */
    for (int round = 0; round < 20000; round++) {
        m = virtio_fn(&f);
        for (int i = 0x40; i < 0x100; i++)
            if (rand() % 6 == 0) m->bytes[i] = (uint8_t)rand();
        for (int b = 0; b < 6; b++) {
            f.bar[b].kind = (uint8_t)(rand() % 5);
            f.bar[b].placed = rand() % 4 != 0;
            f.bar[b].size = 1ull << (rand() % 20);
        }
        if (virtio_pci_find(&cfg, &f, &l) != 0) continue;
        const struct virtio_pci_region *r[4] = { &l.common, &l.notify, &l.isr, &l.device };
        for (int i = 0; i < 4; i++) {
            if (i == 3 && !l.has_device) continue;
            const struct pci_bar *b = &f.bar[r[i]->bar];
            CHECK(r[i]->bar < 6 && b->placed && (b->kind == PCI_BAR_MEM32 || b->kind == PCI_BAR_MEM64));
            CHECK((uint64_t)r[i]->off + r[i]->len <= b->size && r[i]->len > 0);
        }
        CHECK(l.common.off % 4 == 0 && l.common.len >= VPC_MIN_LEN && l.notify.off % 2 == 0 && l.notify.len >= 2);
        CHECK(!l.has_device || l.device.off % 4 == 0);
        CHECK(l.notify_mult == 0 || (l.notify_mult % 2 == 0 && (l.notify_mult & (l.notify_mult - 1)) == 0));
        for (int q = 0; q < 4; q++) {
            uint32_t o;
            if (virtio_pci_notify_at(&l, (uint16_t)rand(), &o) == 0)
                CHECK(o >= l.notify.off && (uint64_t)o + 2 <= (uint64_t)l.notify.off + l.notify.len);
        }
    }
}

/* ---- MSI-X and GICv2m (P4) ---- */

static void put32(struct mfunc *m, uint32_t p, uint32_t v) { memcpy(&m->bytes[p], &v, 4); }

/* The capability QEMU showed (msix-observe): after a virtio one, 3
 * vectors, the table at the start of a 4 KiB BAR1. */
static struct mfunc *msix_fn(struct pci_func *f) {
    struct mfunc *m = virtio_fn(f);
    m->bytes[0x71] = 0x98;
    put32(m, 0x98, 0x00020011);
    put32(m, 0x9c, 0x00000001);
    put32(m, 0xa0, 0x00000801);
    f->bar[1].kind = PCI_BAR_MEM32;
    f->bar[1].placed = 1;
    f->bar[1].size = 0x1000;
    return m;
}

static void test_msix(void) {
    struct pci_func f;
    struct pci_msix x;
    struct mfunc *m = msix_fn(&f);
    CHECK(pci_msix_find(&cfg, &f, &x) == 0);
    CHECK(x.at == 0x98 && x.vectors == 3 && x.bar == 1 && x.off == 0);
    m->bytes[0x71] = 0;                                     /* no such capability */
    CHECK(pci_msix_find(&cfg, &f, &x) == -1 && x.at == 0);
    m = msix_fn(&f);
    m->status = 0;                                          /* no list: nothing is read as one, */
    f.bar[0].kind = PCI_BAR_MEM32;                          /* not even dwords 0 and 4, which would */
    f.bar[0].placed = 1;                                    /* name a table in this BAR */
    f.bar[0].size = 1u << 30;
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);

    /* The count is 11 bits, whatever the bits around it say. */
    f.bar[1].size = 0x10000;
    m->status = PCI_STATUS_CAPS;
    put32(m, 0x98, 0xf8000011);
    CHECK(pci_msix_find(&cfg, &f, &x) == 0 && x.vectors == 1);
    put32(m, 0x98, 0x07ff0011);
    CHECK(pci_msix_find(&cfg, &f, &x) == 0 && x.vectors == 2048);

    /* The table must lie wholly in a placed memory BAR. */
    f.bar[1].size = 0x8000;                                 /* exactly 2048 entries */
    CHECK(pci_msix_find(&cfg, &f, &x) == 0);
    put32(m, 0x9c, 0x00000009);                             /* and 8 bytes further: too long */
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    m = msix_fn(&f);
    put32(m, 0x9c, 0x00000fd1);                             /* the last 3 entries of 4 KiB */
    CHECK(pci_msix_find(&cfg, &f, &x) == 0 && x.off == 0xfd0);
    put32(m, 0x9c, 0x00000fd9);
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    put32(m, 0x9c, 0xfffffff9);                             /* offset + size wraps in 32 bits */
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    put32(m, 0x9c, 0x00000004);                             /* another BAR */
    CHECK(pci_msix_find(&cfg, &f, &x) == 0 && x.bar == 4);
    for (uint32_t b = 5; b < 8; b++) {                      /* 5 isn't placed, 6 and 7 aren't BARs */
        put32(m, 0x9c, b);
        CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    }
    f.bar[5] = f.bar[1];
    put32(m, 0x9c, 5);                                      /* the last BAR there is */
    CHECK(pci_msix_find(&cfg, &f, &x) == 0 && x.bar == 5);
    m = msix_fn(&f);
    f.bar[1].placed = 0;
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    f.bar[1].placed = 1;
    f.bar[1].kind = PCI_BAR_IO;
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    f.bar[1].kind = PCI_BAR_BAD;
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);

    /* On and off: only the two writable bits change. */
    m = msix_fn(&f);
    put32(m, 0x98, 0x40020011);
    CHECK(pci_msix_find(&cfg, &f, &x) == 0);
    pci_msix_enable(&cfg, f.bdf, &x, 1);
    CHECK(m_read(NULL, f.bdf, 0x98) == 0x80020011);         /* on, nothing held back */
    pci_msix_enable(&cfg, f.bdf, &x, 0);
    CHECK(m_read(NULL, f.bdf, 0x98) == 0x00020011);
    CHECK(m_read(NULL, f.bdf, 0x9c) == 1 && m_read(NULL, f.bdf, 0xa0) == 0x801);

    /* A capability cut off by the end of the 256 bytes. */
    m = msix_fn(&f);
    m->bytes[0x71] = 0xf8;
    put32(m, 0xf8, 0x00020011);
    put32(m, 0xfc, 0x00000001);
    CHECK(pci_msix_find(&cfg, &f, &x) == -1);
    m->bytes[0x71] = 0xf4;
    put32(m, 0xf4, 0x00020011);
    put32(m, 0xf8, 0x00000001);
    CHECK(pci_msix_find(&cfg, &f, &x) == 0 && x.at == 0xf4);

    /* Random bytes: whatever is found lies inside its BAR. */
    srand(28);
    int found = 0;
    for (int n = 0; n < 20000; n++) {
        m = msix_fn(&f);
        for (uint32_t i = 0x98; i < 0xa4; i++)
            if (rand() % 3 == 0) m->bytes[i] = (uint8_t)rand();
        if (rand() % 4) { m->bytes[0x98] = PCI_CAP_MSIX; m->bytes[0x9e] = m->bytes[0x9f] = 0; }
        for (int b = 0; b < 6; b++) {
            f.bar[b].kind = (uint8_t)(rand() % 5);
            f.bar[b].placed = rand() % 4 != 0;
            f.bar[b].size = 1ull << (rand() % 20);
        }
        if (pci_msix_find(&cfg, &f, &x) != 0) continue;
        found++;
        const struct pci_bar *b = &f.bar[x.bar < 6 ? x.bar : 0];
        CHECK(x.bar < 6 && b->placed && (b->kind == PCI_BAR_MEM32 || b->kind == PCI_BAR_MEM64));
        CHECK(x.vectors >= 1 && x.vectors <= 2048 && x.off % 8 == 0);
        CHECK((uint64_t)x.off + 16ull * x.vectors <= b->size);
    }
    CHECK(found > 500);
}

static void test_v2m(void) {
    uint32_t a = 0, n = 0;
    CHECK(v2m_range(0x00500040, &a, &n) == 0 && a == 80 && n == 64);   /* QEMU's */
    CHECK(v2m_range(32u << 16 | 988, &a, &n) == 0 && a == 32 && n == 988);   /* every SPI */
    CHECK(v2m_range(32u << 16 | 989, &a, &n) == -1);        /* 1020 isn't one */
    CHECK(v2m_range(31u << 16 | 4, &a, &n) == -1);          /* a PPI */
    CHECK(v2m_range(1019u << 16 | 1, &a, &n) == 0 && a == 1019 && n == 1);
    CHECK(v2m_range(1019u << 16 | 2, &a, &n) == -1);
    CHECK(v2m_range(80u << 16, &a, &n) == -1);
    CHECK(v2m_range(0x04500040, &a, &n) == -1 && v2m_range(0x00500440, &a, &n) == -1);   /* no bit ignored */
    CHECK(v2m_range(0, &a, &n) == -1 && v2m_range(0xffffffffu, &a, &n) == -1);
}

static void test_msi_plan(void) {
    struct msi_plan p;
    msi_plan_make(2, 3, 64, &p);                            /* one each */
    CHECK(p.vectors == 3 && p.config == 0 && p.queue[0] == 1 && p.queue[1] == 2);
    msi_plan_make(2, 2, 64, &p);                            /* a short table: one for all */
    CHECK(p.vectors == 1 && p.config == 0 && p.queue[0] == 0 && p.queue[1] == 0);
    msi_plan_make(2, 3, 2, &p);                             /* short of SPIs: the same */
    CHECK(p.vectors == 1);
    msi_plan_make(2, 3, 3, &p);
    CHECK(p.vectors == 3);
    msi_plan_make(2, 3, 0, &p);
    CHECK(p.vectors == 0);
    msi_plan_make(2, 0, 64, &p);
    CHECK(p.vectors == 0);
    msi_plan_make(MSI_PLAN_QUEUES + 1, 100, 100, &p);       /* more queues than a plan holds */
    CHECK(p.vectors == 1);
    for (uint32_t q = 0; q <= MSI_PLAN_QUEUES; q++)
        for (uint32_t t = 0; t < 12; t++)
            for (uint32_t s = 0; s < 12; s++) {
                msi_plan_make(q, t, s, &p);
                CHECK(p.vectors <= t && p.vectors <= s);
                CHECK(p.vectors == (q + 1 <= t && q + 1 <= s ? q + 1 : t && s ? 1 : 0));
                for (uint32_t k = 0; k < q; k++) CHECK(p.queue[k] == (p.vectors > 1 ? k + 1 : 0));
                CHECK(p.config == 0);
            }
}

int main(void) {
    test_scan_and_size();
    test_assign();
    test_caps();
    test_bridges();
    test_fuzz();
    test_bridge_fuzz();
    test_intx_route();
    test_virtio_pci();
    test_msix();
    test_v2m();
    test_msi_plan();
    CHECK_DONE("pci");
}
