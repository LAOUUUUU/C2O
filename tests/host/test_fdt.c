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
    CHECK_DONE("fdt");
}
