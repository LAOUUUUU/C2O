/* Host tests for the DTB reader, against QEMU virt's own DTB (dumped with
 * -machine dumpdtb) plus damaged copies of it. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "fdt.h"

static uint8_t *load(const char *path, size_t *len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) { perror(path); exit(2); }
    static uint8_t data[1 << 20];
    *len = fread(data, 1, sizeof data, fp);
    fclose(fp);
    return data;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

/* A small DTB builder for hand-made trees (bus translation tests). */
struct builder {
    uint8_t st[8192];
    uint32_t sn;
    char strs[1024];
    uint32_t strn;
};

static void b_word(struct builder *b, uint32_t v) { put_be32(b->st + b->sn, v); b->sn += 4; }

static void b_begin(struct builder *b, const char *name) {
    b_word(b, 1);
    size_t n = strlen(name) + 1;
    memcpy(b->st + b->sn, name, n);
    b->sn += (uint32_t)((n + 3) & ~3u);
}

static void b_end(struct builder *b) { b_word(b, 2); }

static void b_prop(struct builder *b, const char *name, const void *val, uint32_t len) {
    uint32_t off = 0;
    while (off < b->strn && strcmp(b->strs + off, name)) off += (uint32_t)strlen(b->strs + off) + 1;
    if (off >= b->strn) {
        off = b->strn;
        memcpy(b->strs + off, name, strlen(name) + 1);
        b->strn += (uint32_t)strlen(name) + 1;
    }
    b_word(b, 3);
    b_word(b, len);
    b_word(b, off);
    memcpy(b->st + b->sn, val, len);
    b->sn += (len + 3) & ~3u;
}

/* A property of n 32-bit cells. */
static void b_cells(struct builder *b, const char *name, int n, const uint32_t *v) {
    uint8_t buf[256];
    for (int i = 0; i < n; i++) put_be32(buf + 4 * i, v[i]);
    b_prop(b, name, buf, (uint32_t)(4 * n));
}
#define CELLS(b, name, ...) do { const uint32_t v_[] = { __VA_ARGS__ }; \
    b_cells(b, name, (int)(sizeof v_ / 4), v_); } while (0)

static void b_bus(struct builder *b, uint32_t ac, uint32_t sc) {
    CELLS(b, "#address-cells", ac);
    CELLS(b, "#size-cells", sc);
}

/* Lay out header, empty reservation block, structure and strings. The
 * buffer is malloc'd at exactly the blob's size (ASan sees overruns). */
static uint8_t *b_finish(struct builder *b, uint32_t *total) {
    b_word(b, 9);
    uint32_t off_struct = 56, off_strings = off_struct + b->sn;
    *total = off_strings + b->strn;
    uint8_t *blob = calloc(1, *total);
    put_be32(blob + 0, 0xd00dfeed);
    put_be32(blob + 4, *total);
    put_be32(blob + 8, off_struct);
    put_be32(blob + 12, off_strings);
    put_be32(blob + 16, 40);
    put_be32(blob + 20, 17);
    put_be32(blob + 24, 16);
    put_be32(blob + 32, b->strn);
    put_be32(blob + 36, b->sn);
    memcpy(blob + off_struct, b->st, b->sn);
    memcpy(blob + off_strings, b->strs, b->strn);
    return blob;
}

/* fdt_reg translates through every bus's "ranges" (Devicetree spec v0.4,
 * 2.3.8): no ranges = not reachable from the CPU, empty ranges = identity,
 * nested buses compose; fdt_reg_raw gives the bus-local value. */
static void test_ranges(void) {
    static struct builder bb;
    struct builder *b = &bb;
    memset(b, 0, sizeof *b);
    b_begin(b, "");
    b_bus(b, 2, 2);
    b_begin(b, "soc");                                  /* 0 -> 0x10000000, 1 MiB */
    b_bus(b, 1, 1);
    CELLS(b, "ranges", 0x0, 0x0, 0x10000000, 0x100000);
    b_begin(b, "uart@1000");
    CELLS(b, "reg", 0x1000, 0x100, 0x2000, 0x10);
    b_end(b);
    b_begin(b, "bus2");                                 /* nested: 0 -> soc 0x20000, 4 KiB */
    b_bus(b, 1, 1);
    CELLS(b, "ranges", 0x0, 0x20000, 0x1000);
    b_begin(b, "dev@10");
    CELLS(b, "reg", 0x10, 0x20);
    b_end(b);
    b_begin(b, "across");                               /* runs past the window */
    CELLS(b, "reg", 0x800, 0x1000);
    b_end(b);
    b_begin(b, "outside");                              /* starts past the window */
    CELLS(b, "reg", 0x1000, 0x4);
    b_end(b);
    b_begin(b, "edge");                                 /* empty, at the window's end */
    CELLS(b, "reg", 0x1000, 0x0);
    b_end(b);
    b_begin(b, "full");                                 /* exactly the window */
    CELLS(b, "reg", 0x0, 0x1000);
    b_end(b);
    b_begin(b, "empty@0");                              /* empty, at its start */
    CELLS(b, "reg", 0x0, 0x0);
    b_end(b);
    b_end(b);
    b_begin(b, "ident");                                /* empty ranges: identity */
    b_bus(b, 1, 1);
    b_prop(b, "ranges", "", 0);
    b_begin(b, "dev@500");
    CELLS(b, "reg", 0x500, 0x10);
    b_end(b);
    b_end(b);
    b_begin(b, "noranges");                             /* no ranges: no CPU address */
    b_bus(b, 1, 1);
    b_begin(b, "dev");
    CELLS(b, "reg", 0x0, 0x10);
    b_end(b);
    b_end(b);
    b_begin(b, "multi");                                /* two windows */
    b_bus(b, 1, 1);
    CELLS(b, "ranges", 0x0, 0x40000, 0x100, 0x1000, 0x50000, 0x100);
    b_begin(b, "dev@1010");
    CELLS(b, "reg", 0x1010, 0x10);
    b_end(b);
    b_begin(b, "gap@500");                              /* between the windows */
    CELLS(b, "reg", 0x500, 0x10);
    b_end(b);
    b_end(b);
    b_begin(b, "badlen");                               /* ranges not whole entries */
    b_bus(b, 1, 1);
    CELLS(b, "ranges", 0x0, 0x0, 0x100, 0x5);
    b_begin(b, "dev");
    CELLS(b, "reg", 0x0, 0x10);
    b_end(b);
    b_end(b);
    b_end(b);                                           /* /soc */
    b_begin(b, "wide");                                 /* 64-bit child addresses */
    b_bus(b, 2, 2);
    CELLS(b, "ranges", 0x1, 0x0, 0x0, 0x30000000, 0x0, 0x1000);
    b_begin(b, "dev");
    CELLS(b, "reg", 0x1, 0x10, 0x0, 0x10);
    b_end(b);
    b_begin(b, "low");                                  /* below the window's start */
    CELLS(b, "reg", 0x0, 0xfff0, 0x0, 0x10);
    b_end(b);
    b_end(b);
    b_begin(b, "high");                                 /* parent address + offset wraps */
    b_bus(b, 1, 1);
    CELLS(b, "ranges", 0x0, 0xffffffff, 0xfffff000, 0x2000);
    b_begin(b, "dev");
    CELLS(b, "reg", 0x1800, 0x10);
    b_end(b);
    b_begin(b, "ok");
    CELLS(b, "reg", 0x100, 0x10);
    b_end(b);
    b_end(b);
    b_begin(b, "pci");                                  /* 3-cell child addresses */
    b_bus(b, 3, 2);
    CELLS(b, "ranges", 0x02000000, 0x0, 0x0, 0x0, 0x40000000, 0x0, 0x1000);
    b_begin(b, "dev");
    CELLS(b, "reg", 0x02000000, 0x0, 0x10, 0x0, 0x10);
    b_end(b);
    b_end(b);
    b_begin(b, "memory@80000000");                      /* under / : no translation */
    CELLS(b, "reg", 0x0, 0x80000000, 0x0, 0x1000);
    b_end(b);
    b_begin(b, "cpus");                                 /* no ranges: raw ids still read */
    b_bus(b, 1, 0);
    b_begin(b, "cpu@0");
    b_prop(b, "device_type", "cpu", 4);
    CELLS(b, "reg", 0x0);
    b_end(b);
    b_begin(b, "cpu@101");
    b_prop(b, "device_type", "cpu", 4);
    CELLS(b, "reg", 0x101);
    b_end(b);
    b_end(b);
    b_end(b);                                           /* / */

    uint32_t total;
    uint8_t *blob = b_finish(b, &total);
    struct fdt f;
    uint64_t a, s;
    CHECK(fdt_open(&f, blob, total) == 0);
    int n;

    n = fdt_find_path(&f, "/soc/uart");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x10001000 && s == 0x100);
    CHECK(fdt_reg(&f, n, 1, &a, &s) == 0 && a == 0x10002000 && s == 0x10);
    CHECK(fdt_reg(&f, n, 2, &a, &s) != 0);
    CHECK(fdt_reg_raw(&f, n, 0, &a, &s) == 0 && a == 0x1000 && s == 0x100);
    n = fdt_find_path(&f, "/soc/bus2/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x10020010 && s == 0x20);
    CHECK(fdt_reg_raw(&f, n, 0, &a, &s) == 0 && a == 0x10);
    n = fdt_find_path(&f, "/soc/bus2/across");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/soc/bus2/outside");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/soc/bus2/edge");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/soc/bus2/full");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x10020000 && s == 0x1000);
    n = fdt_find_path(&f, "/soc/bus2/empty");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x10020000 && s == 0);
    n = fdt_find_path(&f, "/soc/ident/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x10000500 && s == 0x10);
    n = fdt_find_path(&f, "/soc/noranges/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    CHECK(fdt_reg_raw(&f, n, 0, &a, &s) == 0 && a == 0);
    n = fdt_find_path(&f, "/soc/multi/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x10050010 && s == 0x10);
    n = fdt_find_path(&f, "/soc/multi/gap");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/soc/badlen/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/wide/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x30000010 && s == 0x10);
    n = fdt_find_path(&f, "/wide/low");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/high/dev");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/high/ok");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0xfffffffffffff100ull);
    n = fdt_find_path(&f, "/pci/dev");                  /* more than 2 cells: refused */
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) != 0);
    n = fdt_find_path(&f, "/memory");
    CHECK(n >= 0 && fdt_reg(&f, n, 0, &a, &s) == 0 && a == 0x80000000 && s == 0x1000);
    uint64_t ids[4];
    CHECK(fdt_cpu_ids(&f, ids, 4) == 2 && ids[0] == 0 && ids[1] == 0x101);
    /* The root has no parent, so no reg of its own. */
    CHECK(fdt_reg(&f, 0, 0, &a, &s) != 0);

    /* Damage anywhere must never crash the translation (ASan watches). */
    uint8_t *bad = malloc(total);
    srand(7);
    for (int round = 0; round < 20000; round++) {
        memcpy(bad, blob, total);
        for (int k = 0; k < 4; k++) bad[56 + rand() % (total - 56)] = (uint8_t)rand();
        struct fdt g;
        if (fdt_open(&g, bad, total) != 0) continue;
        for (int c = 0; c < 40; c++) {
            int node = c * 4 * (rand() % 64);
            fdt_reg(&g, node, rand() % 3, &a, &s);
        }
        static const char *const paths[] = { "/soc/uart", "/soc/bus2/dev", "/wide/dev", "/high/ok" };
        for (int p = 0; p < 4; p++) {
            int node = fdt_find_path(&g, paths[p]);
            if (node >= 0) fdt_reg(&g, node, 0, &a, &s);
        }
    }
    free(bad);
    free(blob);
}

/* ---- PCI host bridge (G-utm P0) ---- */

static uint8_t *load_copy(const char *path, size_t *len) {
    uint8_t *d = load(path, len);
    uint8_t *c = malloc(*len);
    memcpy(c, d, *len);
    return c;
}

#define PHYS_HI(bus, dev, fn) ((uint32_t)(bus) << 16 | (uint32_t)(dev) << 11 | (uint32_t)(fn) << 8)

/* QEMU virt with GICv3: the host bridge, its windows, INTx and the ITS. */
static void test_pci_qemu(const char *path, const char *msi_compat, uint64_t msi_reg) {
    size_t len;
    uint8_t *dtb = load_copy(path, &len);
    if (len == 0) {                  /* this QEMU can't make the tree (Makefile) */
        printf("fdt: SKIP %s (empty: QEMU has no such machine option)\n", path);
        free(dtb);
        return;
    }
    struct fdt f;
    CHECK(fdt_open(&f, dtb, len) == 0);
    int host = fdt_find_compatible(&f, "pci-host-ecam-generic", -1);
    CHECK(host >= 0);
    uint64_t addr, size;
    CHECK(fdt_reg(&f, host, 0, &addr, &size) == 0);
    CHECK(addr == 0x4010000000ull && size == 0x10000000);      /* highmem ECAM, 256 buses */

    struct fdt_pci_window w[8];
    CHECK(fdt_pci_windows(&f, host, w, 8) == 3);
    CHECK(w[0].space == FDT_PCI_IO && !w[0].prefetch && w[0].pci == 0 &&
          w[0].cpu == 0x3eff0000 && w[0].size == 0x10000);
    CHECK(w[1].space == FDT_PCI_MEM32 && !w[1].prefetch && w[1].pci == 0x10000000 &&
          w[1].cpu == 0x10000000 && w[1].size == 0x2eff0000);
    CHECK(w[2].space == FDT_PCI_MEM64 && !w[2].prefetch && w[2].pci == 0x8000000000ull &&
          w[2].cpu == 0x8000000000ull && w[2].size == 0x8000000000ull);
    CHECK(fdt_pci_windows(&f, host, w, 2) == 2);                /* capped at max */
    CHECK(fdt_pci_windows(&f, host, w, 0) == 0);

    uint32_t first = 99, last = 99;
    CHECK(fdt_pci_bus_range(&f, host, &first, &last) == 0 && first == 0 && last == 0xff);

    /* interrupt-map: 4 slots x INTA-D onto SPIs 3-6, rotated per slot,
     * level-triggered. Slot s, pin p -> SPI 3 + (s + p - 1) % 4. */
    for (uint32_t dev = 0; dev < 32; dev++)
        for (uint32_t pin = 1; pin <= 4; pin++) {
            uint32_t intid = 0;
            int edge = -1;
            int r = fdt_pci_intx(&f, host, PHYS_HI(0, dev, 0), pin, &intid, &edge);
            CHECK(r == 0 && intid == 32 + 3 + (dev % 4 + pin - 1) % 4 && edge == 0);
        }
    uint32_t intid, intid2;
    int edge;
    /* Bus and function bits are masked out. */
    CHECK(fdt_pci_intx(&f, host, PHYS_HI(0, 1, 0), 2, &intid, &edge) == 0);
    CHECK(fdt_pci_intx(&f, host, PHYS_HI(5, 1, 7), 2, &intid2, &edge) == 0 && intid2 == intid);
    CHECK(fdt_pci_intx(&f, host, PHYS_HI(0, 1, 0), 0, &intid, &edge) != 0);   /* no pin */
    CHECK(fdt_pci_intx(&f, host, PHYS_HI(0, 1, 0), 5, &intid, &edge) != 0);
    CHECK(fdt_pci_intx(&f, 0, PHYS_HI(0, 1, 0), 1, &intid, &edge) != 0);     /* not a bridge */

    /* MSI controller: rid maps 1:1 onto msi_compat. */
    int ctrl = -2;
    uint32_t id = 0;
    CHECK(fdt_pci_msi(&f, host, 0x0008, &ctrl, &id) == 0 && id == 0x0008);
    CHECK(ctrl >= 0 && fdt_is_compatible(&f, ctrl, msi_compat));
    CHECK(fdt_reg(&f, ctrl, 0, &addr, &size) == 0 && addr == msi_reg);
    CHECK(fdt_pci_msi(&f, host, 0xffff, &ctrl, &id) == 0 && id == 0xffff);
    CHECK(fdt_pci_msi(&f, host, 0x10000, &ctrl, &id) != 0);              /* past the map */
    CHECK(fdt_pci_msi(&f, 0, 0, &ctrl, &id) != 0);                       /* no map at all */

    /* Random damage anywhere in the structure block must never read
     * outside the blob (ASan watches) or loop. Only the damaged bytes are
     * put back each round, so 100,000 rounds stay quick. */
    uint32_t span = f.off_struct + f.size_struct;
    srand(28);
    for (int round = 0; round < 100000; round++) {
        uint32_t at[6];
        uint8_t old[6];
        for (int k = 0; k < 6; k++) {
            at[k] = f.off_struct + (uint32_t)rand() % (span - f.off_struct);
            old[k] = dtb[at[k]];
            dtb[at[k]] = (uint8_t)rand();
        }
        struct fdt g;
        if (fdt_open(&g, dtb, len) == 0) {
            int h = fdt_find_compatible(&g, "pci-host-ecam-generic", -1);
            if (h >= 0) {
                fdt_pci_windows(&g, h, w, 8);
                fdt_pci_bus_range(&g, h, &first, &last);
                fdt_pci_intx(&g, h, PHYS_HI(0, (uint32_t)rand() % 32, 0), 1 + (uint32_t)rand() % 4,
                             &intid, &edge);
                fdt_pci_msi(&g, h, (uint32_t)rand() & 0x1ffff, &ctrl, &id);
            }
        }
        for (int k = 5; k >= 0; k--) dtb[at[k]] = old[k];
    }
    free(dtb);
}

/* Hand-made bridges: the corner cases QEMU's trees don't have. */
static void test_pci_made(void) {
    static struct builder bb;
    struct builder *b = &bb;
    memset(b, 0, sizeof *b);
    b_begin(b, "");
    b_bus(b, 2, 2);
    b_begin(b, "gic");                                   /* phandle 1: GIC form */
    CELLS(b, "phandle", 1);
    b_prop(b, "interrupt-controller", "", 0);
    CELLS(b, "#interrupt-cells", 3);
    b_bus(b, 2, 2);
    b_begin(b, "msi-a");                                 /* phandle 2 */
    CELLS(b, "phandle", 2);
    b_prop(b, "msi-controller", "", 0);
    b_end(b);
    b_begin(b, "msi-b");                                 /* phandle 3 */
    CELLS(b, "phandle", 3);
    b_prop(b, "msi-controller", "", 0);
    b_end(b);
    b_begin(b, "not-msi");                               /* phandle 4: no msi-controller */
    CELLS(b, "phandle", 4);
    b_end(b);
    b_end(b);
    b_begin(b, "plain");                                 /* phandle 5: 3 cells, not a controller */
    CELLS(b, "phandle", 5);
    CELLS(b, "#interrupt-cells", 3);
    b_end(b);
    b_begin(b, "gic1");                                  /* phandle 6: no #address-cells (0) */
    CELLS(b, "phandle", 6);
    b_prop(b, "interrupt-controller", "", 0);
    CELLS(b, "#interrupt-cells", 3);
    b_end(b);

    /* A: two windows (prefetchable 64-bit, 32-bit with a PCI != CPU
     * offset), a config-space entry that is skipped; a split msi-map with a
     * mask; interrupt-map with 1-cell size, a parent with no address cells. */
    b_begin(b, "pci-a");
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "#interrupt-cells", 1);
    CELLS(b, "ranges",
          0x00000000, 0, 0,          0x0, 0x0,           0, 0x1000,      /* config: skipped */
          0x43000000, 0x1, 0x0,      0x5, 0x0,           0x1, 0x0,       /* 64-bit, prefetch */
          0x02000000, 0x0, 0x1000,   0x0, 0x20001000,    0x0, 0x100000); /* 32-bit, offset */
    CELLS(b, "bus-range", 2, 9);
    CELLS(b, "interrupt-map-mask", 0xf800, 0, 0, 7);
    CELLS(b, "interrupt-map",
          0x0800, 0, 0, 1,   6, 0, 20, 1,          /* dev 1 INTA -> gic1 SPI 20, edge */
          0x1000, 0, 0, 2,   1, 0, 0, 0, 21, 4,    /* dev 2 INTB -> gic SPI 21, level */
          0x1800, 0, 0, 0,   1, 0, 0, 0, 22, 4);   /* pin 0 (no pin): never looked up */
    CELLS(b, "msi-map-mask", 0xff);
    CELLS(b, "msi-map", 0x00, 2, 0x100, 0x10,     /* rids 0-15 -> a, 0x100 + */
                        0x10, 3, 0x0, 0x10);      /* rids 16-31 -> b */
    b_end(b);

    /* B: msi-parent instead of msi-map; no bus-range; ranges under a
     * translating bus. */
    b_begin(b, "soc");
    b_bus(b, 1, 1);
    CELLS(b, "ranges", 0x0, 0x0, 0x40000000, 0x10000000);
    b_begin(b, "pci-b");
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 1);
    CELLS(b, "ranges", 0x01000000, 0, 0,  0x200000, 0x10000,
                       0x02000000, 0, 0x0, 0x0, 0x1000000);
    CELLS(b, "msi-parent", 3);
    b_end(b);
    b_begin(b, "pci-c");                         /* window outside soc's range */
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 1);
    CELLS(b, "ranges", 0x02000000, 0, 0, 0x0ffff000, 0x2000);
    CELLS(b, "msi-parent", 4);                   /* not an MSI controller */
    b_end(b);
    b_end(b);

    /* Damaged ones. */
    b_begin(b, "pci-d");                         /* #address-cells 2: not PCI */
    b_bus(b, 2, 2);
    CELLS(b, "ranges", 0, 0, 0, 0, 0, 0x1000);
    CELLS(b, "bus-range", 5, 4);
    b_end(b);
    b_begin(b, "pci-e");
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "#interrupt-cells", 1);
    CELLS(b, "ranges", 0x02000000, 0, 0, 0, 0x1000, 0);       /* truncated entry */
    CELLS(b, "bus-range", 0, 256);
    CELLS(b, "interrupt-map-mask", 0xf800, 0, 0);             /* wrong length */
    CELLS(b, "interrupt-map", 0x0, 0, 0, 1, 1, 0, 0, 0, 5, 4);
    CELLS(b, "msi-map", 0x0, 2, 0x0);                         /* truncated */
    b_end(b);
    b_begin(b, "pci-f");
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "#interrupt-cells", 1);
    CELLS(b, "ranges", 0x03000000, 0, 0x1000, 0xffffffff, 0xfffff000, 0, 0x2000);  /* CPU wraps */
    CELLS(b, "bus-range", 1);                                 /* one cell */
    CELLS(b, "interrupt-map", 0x0, 0, 0, 1,   5, 0, 7, 4);    /* parent not a controller */
    CELLS(b, "msi-map", 0x0, 99, 0x0, 0x10,                   /* no such phandle */
                        0x10, 4, 0x0, 0x10,                   /* not an msi-controller */
                        0x20, 2, 0xfffffff8, 0x10,            /* id would wrap */
                        0x40, 2, 0x0, 0x10);                  /* rids below 0x40 miss */
    b_end(b);
    b_begin(b, "pci-h");
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "#interrupt-cells", 1);
    CELLS(b, "ranges", 0x02000000, 0xffffffff, 0xfffff000, 0x0, 0x0, 0, 0x2000);   /* PCI wraps */
    CELLS(b, "bus-range", 255, 255);
    /* An unknown phandle: its entry's length can't be known, so nothing
     * after it can be trusted, even a good entry right behind it. */
    CELLS(b, "interrupt-map", 0x0, 0, 0, 1,   99,
                              0x0, 0, 0, 2,   1, 0, 0, 0, 8, 4);
    CELLS(b, "msi-map", 0x0, 2, 0x0, 0x10);
    CELLS(b, "msi-parent", 3);                                /* the map wins, no fallback */
    b_end(b);
    b_begin(b, "pci-i");
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "#interrupt-cells", 1);
    CELLS(b, "ranges", 0x00000000, 0, 0, 0x0, 0x0, 0, 0x1000,     /* config only, */
                       0x22000000, 0, 0, 0x0, 0x0, 0, 0x1000,     /* aliased, */
                       0x06000000, 0, 0, 0x0, 0x0, 0, 0x1000,     /* bit 26 set, */
                       0x02000000, 0, 0, 0x0, 0x0, 0, 0x0);       /* empty window */
    CELLS(b, "interrupt-map", 0x0, 0, 0, 1,   1, 0, 0, 0, 9);     /* cut short */
    b_end(b);
    b_begin(b, "pci-j");                         /* top of the space: end is exactly 2^64 */
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "ranges", 0x03000000, 0xffffffff, 0xfffff000, 0xffffffff, 0xfffff000, 0, 0x1000);
    b_end(b);
    b_begin(b, "pci-g");                         /* key cells != 1 */
    CELLS(b, "#address-cells", 3);
    CELLS(b, "#size-cells", 2);
    CELLS(b, "#interrupt-cells", 2);
    CELLS(b, "interrupt-map", 0x0, 0, 0, 1,  1, 0, 0, 0, 5, 4);   /* laid out as if 1 */
    CELLS(b, "msi-parent", 2, 7);                /* specifier cells: not supported */
    b_end(b);
    b_end(b);

    uint32_t total;
    uint8_t *blob = b_finish(b, &total);
    struct fdt f;
    CHECK(fdt_open(&f, blob, total) == 0);
    int a = fdt_find_path(&f, "/pci-a"), pb = fdt_find_path(&f, "/soc/pci-b"),
        pc = fdt_find_path(&f, "/soc/pci-c"), d = fdt_find_path(&f, "/pci-d"),
        e = fdt_find_path(&f, "/pci-e"), pf = fdt_find_path(&f, "/pci-f"),
        g = fdt_find_path(&f, "/pci-g"), ph = fdt_find_path(&f, "/pci-h"),
        pi = fdt_find_path(&f, "/pci-i"), pj = fdt_find_path(&f, "/pci-j");
    int msia = fdt_find_path(&f, "/gic/msi-a"), msib = fdt_find_path(&f, "/gic/msi-b");
    CHECK(a > 0 && pb > 0 && pc > 0 && d > 0 && e > 0 && pf > 0 && g > 0 && ph > 0 && pi > 0 && pj > 0 &&
          msia > 0 && msib > 0);

    struct fdt_pci_window w[4];
    CHECK(fdt_pci_windows(&f, a, w, 4) == 2);
    CHECK(w[0].space == FDT_PCI_MEM64 && w[0].prefetch && w[0].pci == 0x100000000ull &&
          w[0].cpu == 0x500000000ull && w[0].size == 0x100000000ull);
    CHECK(w[1].space == FDT_PCI_MEM32 && !w[1].prefetch && w[1].pci == 0x1000 &&
          w[1].cpu == 0x20001000 && w[1].size == 0x100000);
    CHECK(fdt_pci_windows(&f, pb, w, 4) == 2);                 /* through soc's ranges */
    CHECK(w[0].space == FDT_PCI_IO && w[0].cpu == 0x40200000 && w[0].size == 0x10000);
    CHECK(w[1].space == FDT_PCI_MEM32 && w[1].cpu == 0x40000000 && w[1].size == 0x1000000);
    CHECK(fdt_pci_windows(&f, pc, w, 4) == -1);                /* no CPU address */
    CHECK(fdt_pci_windows(&f, d, w, 4) == -1);
    CHECK(fdt_pci_windows(&f, e, w, 4) == -1);
    CHECK(fdt_pci_windows(&f, pf, w, 4) == -1);
    CHECK(fdt_pci_windows(&f, g, w, 4) == -1);                 /* no ranges */
    CHECK(fdt_pci_windows(&f, ph, w, 4) == -1);                /* PCI side wraps */
    CHECK(fdt_pci_windows(&f, pi, w, 4) == 1);                 /* only the empty one */
    CHECK(w[0].space == FDT_PCI_MEM32 && w[0].size == 0);
    CHECK(fdt_pci_windows(&f, pj, w, 4) == 1 && w[0].cpu == 0xfffffffffffff000ull &&
          w[0].size == 0x1000);

    uint32_t first, last;
    CHECK(fdt_pci_bus_range(&f, a, &first, &last) == 0 && first == 2 && last == 9);
    CHECK(fdt_pci_bus_range(&f, pb, &first, &last) == 0 && first == 0 && last == 255);
    CHECK(fdt_pci_bus_range(&f, d, &first, &last) == -1);
    CHECK(fdt_pci_bus_range(&f, e, &first, &last) == -1);
    CHECK(fdt_pci_bus_range(&f, pf, &first, &last) == -1);
    CHECK(fdt_pci_bus_range(&f, ph, &first, &last) == 0 && first == 255 && last == 255);

    uint32_t intid = 0;
    int edge = -1;
    CHECK(fdt_pci_intx(&f, a, PHYS_HI(3, 1, 2), 1, &intid, &edge) == 0 && intid == 52 && edge == 1);
    CHECK(fdt_pci_intx(&f, a, PHYS_HI(0, 2, 0), 2, &intid, &edge) == 0 && intid == 53 && edge == 0);
    CHECK(fdt_pci_intx(&f, a, PHYS_HI(0, 1, 0), 2, &intid, &edge) == -1);   /* not in the map */
    CHECK(fdt_pci_intx(&f, a, PHYS_HI(0, 3, 0), 1, &intid, &edge) == -1);
    CHECK(fdt_pci_intx(&f, a, PHYS_HI(0, 1, 0), 1, &intid, 0) == 0);        /* edge may be NULL */
    CHECK(fdt_pci_intx(&f, pb, PHYS_HI(0, 0, 0), 1, &intid, &edge) == -1);  /* no map */
    CHECK(fdt_pci_intx(&f, e, PHYS_HI(0, 0, 0), 1, &intid, &edge) == -1);   /* bad mask */
    CHECK(fdt_pci_intx(&f, pf, PHYS_HI(0, 0, 0), 1, &intid, &edge) == -1);   /* not a controller */
    CHECK(fdt_pci_intx(&f, ph, PHYS_HI(0, 0, 0), 1, &intid, &edge) == -1);   /* no such phandle */
    CHECK(fdt_pci_intx(&f, ph, PHYS_HI(0, 0, 0), 2, &intid, &edge) == -1);   /* fails closed */
    CHECK(fdt_pci_intx(&f, a, PHYS_HI(0, 3, 0), 0, &intid, &edge) == -1);    /* pin 0 */
    CHECK(fdt_pci_intx(&f, pi, PHYS_HI(0, 0, 0), 1, &intid, &edge) == -1);   /* cut short */
    CHECK(fdt_pci_intx(&f, g, PHYS_HI(0, 0, 0), 1, &intid, &edge) == -1);

    int ctrl;
    uint32_t id;
    CHECK(fdt_pci_msi(&f, a, 0x03, &ctrl, &id) == 0 && ctrl == msia && id == 0x103);
    CHECK(fdt_pci_msi(&f, a, 0x1f, &ctrl, &id) == 0 && ctrl == msib && id == 0xf);
    CHECK(fdt_pci_msi(&f, a, 0x203, &ctrl, &id) == 0 && ctrl == msia && id == 0x103); /* masked */
    CHECK(fdt_pci_msi(&f, a, 0x20, &ctrl, &id) == -1);
    CHECK(fdt_pci_msi(&f, pb, 0x1234, &ctrl, &id) == 0 && ctrl == msib && id == 0x1234);
    CHECK(fdt_pci_msi(&f, pc, 0, &ctrl, &id) == -1);
    CHECK(fdt_pci_msi(&f, e, 0, &ctrl, &id) == -1);
    CHECK(fdt_pci_msi(&f, pf, 0x05, &ctrl, &id) == -1);
    CHECK(fdt_pci_msi(&f, pf, 0x15, &ctrl, &id) == -1);
    CHECK(fdt_pci_msi(&f, pf, 0x2f, &ctrl, &id) == -1);
    CHECK(fdt_pci_msi(&f, pf, 0x45, &ctrl, &id) == 0 && ctrl == msia && id == 0x5);
    CHECK(fdt_pci_msi(&f, pf, 0x35, &ctrl, &id) == -1);   /* past entry 3, below entry 4 */
    CHECK(fdt_pci_msi(&f, ph, 0x05, &ctrl, &id) == 0 && ctrl == msia);
    CHECK(fdt_pci_msi(&f, ph, 0x15, &ctrl, &id) == -1);   /* map wins over msi-parent */
    CHECK(fdt_pci_msi(&f, pb, 0x10000, &ctrl, &id) == -1);  /* msi-parent: 16-bit rids */
    CHECK(fdt_pci_msi(&f, g, 0, &ctrl, &id) == -1);

    /* One damaged byte (0xff or random) at every offset of the structure and strings:
     * whatever still opens must not crash. */
    for (uint32_t cut = 0; cut < total; cut++) {
        uint8_t *part = malloc(total);
        memcpy(part, blob, total);
        part[56 + cut % (total - 56)] = (uint8_t)(cut & 1 ? 0xff : rand());
        struct fdt t;
        if (fdt_open(&t, part, total) == 0) {
            static const char *const hosts[] = { "/pci-a", "/soc/pci-b", "/soc/pci-c", "/pci-d",
                "/pci-e", "/pci-f", "/pci-g", "/pci-h", "/pci-i", "/pci-j" };
            for (unsigned k = 0; k < sizeof hosts / sizeof hosts[0]; k++) {
                int n = fdt_find_path(&t, hosts[k]);
                if (n < 0) continue;
                fdt_pci_windows(&t, n, w, 4);
                fdt_pci_bus_range(&t, n, &first, &last);
                for (uint32_t pin = 0; pin < 6; pin++) fdt_pci_intx(&t, n, PHYS_HI(0, pin, 0), pin, &intid, &edge);
                fdt_pci_msi(&t, n, cut & 0x3f, &ctrl, &id);
            }
        }
        free(part);
    }
    free(blob);
}

int main(void) {
    size_t len;
    uint8_t *dtb = load(VIRT_DTB, &len);
    struct fdt f;
    uint64_t addr, size;

    CHECK(fdt_total_size(dtb) == len);
    CHECK(fdt_open(&f, dtb, len) == 0);

    /* UART */
    int uart = fdt_find_compatible(&f, "arm,pl011", -1);
    CHECK(uart >= 0);
    CHECK(fdt_reg(&f, uart, 0, &addr, &size) == 0);
    CHECK(addr == 0x9000000 && size == 0x1000);
    CHECK(fdt_reg(&f, uart, 1, &addr, &size) != 0);

    /* Memory: /memory matches memory@40000000 */
    int mem = fdt_find_path(&f, "/memory");
    CHECK(mem >= 0);
    CHECK(fdt_reg(&f, mem, 0, &addr, &size) == 0);
    CHECK(addr == 0x40000000 && size == 512u * 1024 * 1024);

    /* PSCI method */
    int psci = fdt_find_path(&f, "/psci");
    CHECK(psci >= 0);
    uint32_t plen;
    const char *method = fdt_prop(&f, psci, "method", &plen);
    CHECK(method && plen == 4);
    if (method) CHECK_STR(method, "hvc");
    CHECK(fdt_find_path(&f, "/chosen") >= 0);
    CHECK(fdt_find_path(&f, "/") == 0);
    CHECK(fdt_find_path(&f, "/no-such-node") < 0);

    /* Four CPUs, all children of /cpus */
    int cpus = fdt_find_path(&f, "/cpus");
    int count = 0;
    for (int n = fdt_find_compatible(&f, "arm,cortex-a76", -1); n >= 0;
         n = fdt_find_compatible(&f, "arm,cortex-a76", n)) {
        count++;
        CHECK(fdt_parent(&f, n) == cpus);
    }
    CHECK(count == 4);

    /* GICv3: distributor, then redistributor */
    int gic = fdt_find_compatible(&f, "arm,gic-v3", -1);
    CHECK(gic >= 0);
    CHECK(fdt_reg(&f, gic, 0, &addr, &size) == 0 && addr == 0x8000000);
    CHECK(fdt_reg(&f, gic, 1, &addr, &size) == 0 && addr == 0x80a0000);
    CHECK(fdt_is_compatible(&f, gic, "arm,gic-v3"));
    CHECK(!fdt_is_compatible(&f, gic, "arm,gic"));   /* whole entries only */
    CHECK(fdt_prop(&f, gic, "no-such-prop", &plen) == NULL);
    CHECK_STR(fdt_node_name(&f, uart), "pl011@9000000");
    CHECK(fdt_parent(&f, 0) == -1);

    /* Interrupts (GIC 3-cell form): PL011 is SPI 1 = INTID 33; the timer's
     * third entry (virtual timer) is PPI 11 = INTID 27. */
    uint32_t intid;
    int edge = -1;
    CHECK(fdt_interrupt(&f, uart, 0, &intid, &edge) == 0 && intid == 33 && edge == 0);
    CHECK(fdt_interrupt(&f, uart, 1, &intid, 0) != 0);
    int timer = fdt_find_compatible(&f, "arm,armv8-timer", -1);
    CHECK(timer >= 0);
    CHECK(fdt_interrupt(&f, timer, 2, &intid, &edge) == 0 && intid == 27);
    CHECK(fdt_interrupt(&f, timer, 1, &intid, 0) == 0 && intid == 30);
    CHECK(fdt_interrupt(&f, mem, 0, &intid, 0) != 0);   /* no interrupts */
    /* The interrupt parent is the GIC (found through the root's
     * interrupt-parent phandle). */
    uint32_t root_ip_len;
    const uint8_t *root_ip = fdt_prop(&f, 0, "interrupt-parent", &root_ip_len);
    CHECK(root_ip && root_ip_len == 4);
    if (root_ip) CHECK(fdt_by_phandle(&f, fdt_be32(root_ip)) == gic);
    CHECK(fdt_by_phandle(&f, 0xdeadbeef) == -1);


    /* QEMU virt has no /memreserve/ entries; the first child of / exists,
     * and /cpus has 4 cpu children plus cpu-map (whatever its order). */
    CHECK(fdt_memreserve(&f, 0, &addr, &size) == -1);
    CHECK(fdt_child(&f, 0, 0) >= 0);
    int kids = 0;
    for (int c = 0; fdt_child(&f, cpus, c) >= 0; c++) kids++;
    CHECK(kids >= 4);
    CHECK(fdt_parent(&f, fdt_child(&f, cpus, 0)) == cpus);
    CHECK(fdt_child(&f, uart, 0) == -1);

    /* Damaged headers are refused. */
    static uint8_t bad[1 << 20];
    memcpy(bad, dtb, len);
    bad[0] ^= 0xff;
    CHECK(fdt_total_size(bad) == 0);
    CHECK(fdt_open(&f, bad, len) < 0);
    CHECK(fdt_open(&f, dtb, len - 1) < 0);           /* totalsize > buffer */
    memcpy(bad, dtb, len);
    put_be32(bad + 8, (uint32_t)len);                /* struct block past end */
    CHECK(fdt_open(&f, bad, len) < 0);
    memcpy(bad, dtb, len);
    put_be32(bad + 20, 3);                           /* version too old */
    CHECK(fdt_open(&f, bad, len) < 0);
    CHECK(fdt_open(&f, dtb, 20) < 0);                /* shorter than a header */
    memcpy(bad, dtb, len);
    put_be32(bad + 20, 16);                          /* v16 has no size_dt_struct */
    CHECK(fdt_open(&f, bad, len) < 0);
    /* "/memory" must not match a node named "memory2"; an explicit unit
     * address must match exactly. */
    CHECK(fdt_find_path(&f, "/memory@40000000") == mem);
    CHECK(fdt_find_path(&f, "/memory@40000001") < 0);
    CHECK(fdt_find_path(&f, "/memor") < 0);                /* shorter than a header */

    /* A tree cut off mid-way, in a buffer of exactly its own size: walking
     * past the end of the structure block must stop, not read beyond it
     * (ASan sees any overrun because nothing follows the allocation). */
    {
        const uint32_t total = 64;
        uint8_t *tiny = malloc(total);
        memset(tiny, 0, total);
        put_be32(tiny + 0, 0xd00dfeed);
        put_be32(tiny + 4, total);
        put_be32(tiny + 8, 56);      /* off_dt_struct */
        put_be32(tiny + 12, 64);     /* off_dt_strings */
        put_be32(tiny + 16, 40);     /* off_mem_rsvmap */
        put_be32(tiny + 20, 17);
        put_be32(tiny + 24, 16);
        put_be32(tiny + 32, 0);      /* size_dt_strings */
        put_be32(tiny + 36, 8);      /* size_dt_struct: BEGIN_NODE "" only */
        put_be32(tiny + 56, 1);      /* FDT_BEGIN_NODE, empty name, no END */
        struct fdt t;
        CHECK(fdt_open(&t, tiny, total) == 0);
        CHECK(fdt_find_compatible(&t, "arm,pl011", -1) == -1);
        CHECK(fdt_find_path(&t, "/cpus") == -1);
        CHECK(fdt_parent(&t, 0) == -1);
        CHECK(fdt_prop(&t, 0, "reg", &plen) == NULL);
        free(tiny);
    }

    /* A /memreserve/ block with one entry. */
    {
        const uint32_t total = 84;
        uint8_t *rb = malloc(total);
        memset(rb, 0, total);
        put_be32(rb + 0, 0xd00dfeed);
        put_be32(rb + 4, total);
        put_be32(rb + 8, 72);        /* off_dt_struct */
        put_be32(rb + 12, 84);       /* off_dt_strings */
        put_be32(rb + 16, 40);       /* off_mem_rsvmap */
        put_be32(rb + 20, 17);
        put_be32(rb + 24, 16);
        put_be32(rb + 36, 12);       /* BEGIN_NODE "", END_NODE, END */
        put_be32(rb + 44, 0x1000);   /* entry 0: address 0x1000 */
        put_be32(rb + 52, 0x2000);   /*          size 0x2000 */
        put_be32(rb + 72, 1);
        put_be32(rb + 80, 2);
        struct fdt t;
        CHECK(fdt_open(&t, rb, total) == 0);
        CHECK(fdt_memreserve(&t, 0, &addr, &size) == 0 && addr == 0x1000 && size == 0x2000);
        CHECK(fdt_memreserve(&t, 1, &addr, &size) == -1);
        put_be32(rb + 16, 76);       /* reservation block running off the end */
        CHECK(fdt_open(&t, rb, total) < 0);
        put_be32(rb + 16, 0);        /* inside the header */
        CHECK(fdt_open(&t, rb, total) < 0);
        free(rb);
    }

    /* Random damage inside the blocks must never crash (ASan watches). */
    srand(1);
    for (int round = 0; round < 3000; round++) {
        memcpy(bad, dtb, len);
        for (int k = 0; k < 8; k++) bad[40 + rand() % (len - 40)] = (uint8_t)rand();
        if (fdt_open(&f, bad, len) != 0) continue;
        for (int n = fdt_find_compatible(&f, "arm,pl011", -1), guard = 0; n >= 0 && guard < 64;
             n = fdt_find_compatible(&f, "arm,pl011", n), guard++) {
            fdt_reg(&f, n, 0, &addr, &size);
            fdt_parent(&f, n);
            fdt_node_name(&f, n);
        }
        fdt_find_path(&f, "/psci");
        fdt_find_path(&f, "/cpus/cpu@1");
        uint64_t junk[4];
        fdt_cpu_ids(&f, junk, 4);
    }
    /* CPU ids (MPIDR affinity from reg) of the enabled cpus, in order. */
    {
        uint64_t ids[8];
        CHECK(fdt_open(&f, dtb, len) == 0);
        CHECK(fdt_cpu_ids(&f, ids, 8) == 4);
        CHECK(ids[0] == 0 && ids[1] == 1 && ids[2] == 2 && ids[3] == 3);
        CHECK(fdt_cpu_ids(&f, ids, 2) == 2);          /* capped at max */
        CHECK(ids[1] == 1);
    }
    test_ranges();
    test_pci_qemu(VIRT_DTB, "arm,gic-v3-its", 0x8080000);
    test_pci_qemu(VIRT_V2M_DTB, "arm,gic-v2m-frame", 0x8020000);
    test_pci_made();
    CHECK_DONE("fdt");
}
