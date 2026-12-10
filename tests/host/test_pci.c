/* Host tests for the pure PCI core (kernel/drivers/pci_core.cpp, decision
 * 028) on a model of configuration space: BARs that keep their type bits
 * and drop the address bits below their size, a Command register with the
 * writable bits QEMU showed (docs/CLEANROOM.md), capability lists. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "pci.h"

struct mfunc {
    int present;
    uint32_t id, class_rev;
    uint8_t hdr;               /* with the multi-function bit */
    uint16_t cmd, status;
    uint8_t pin;
    uint32_t ro[6];            /* read-only low bits of each BAR (type bits) */
    uint32_t amask[6];         /* writable address bits */
    uint32_t bar[6];
    uint8_t bytes[256];        /* everything else (capabilities) */
    int sized_decoding;        /* a BAR got all ones while decoding was on */
};

static struct mfunc model[32][8];

static struct mfunc *at(uint32_t bdf) {
    if (PCI_BUS(bdf) != 0) return NULL;
    struct mfunc *m = &model[PCI_DEV(bdf)][PCI_FN(bdf)];
    return m->present ? m : NULL;
}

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
    if (off >= PCI_BAR0 && off < PCI_BAR0 + 24) return m->bar[(off - PCI_BAR0) / 4];
    if (off < 256) return m->bytes[off] | m->bytes[off + 1] << 8 | m->bytes[off + 2] << 16 | (uint32_t)m->bytes[off + 3] << 24;
    return 0;
}

static void m_write(void *ctx, uint32_t bdf, uint32_t off, uint32_t v) {
    (void)ctx;
    CHECK(off % 4 == 0 && off < 4096);
    struct mfunc *m = at(bdf);
    if (!m) return;
    if (off == PCI_CMD_STATUS) { m->cmd = (uint16_t)(v & 0x0507); return; }
    if (off >= PCI_BAR0 && off < PCI_BAR0 + 24) {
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
    CHECK(pci_size_bars(&cfg, &f[7]) == 0);                /* type 1: none here */
    for (int i = 0; i < 6; i++) CHECK(f[7].bar[i].kind == PCI_BAR_NONE);
    CHECK(pci_program(&cfg, &f[7]) == 0 && !f[7].decode);  /* and no decoding: P2 */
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

int main(void) {
    test_scan_and_size();
    test_assign();
    test_caps();
    test_fuzz();
    CHECK_DONE("pci");
}
