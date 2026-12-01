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
    CHECK_DONE("fdt");
}
