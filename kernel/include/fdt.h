/* Flattened device tree (DTB) reader. Our own code, written from the
 * Devicetree Specification (devicetree.org, v0.4), chapter 5. Every read is
 * bounds-checked: a damaged blob gives errors, never a crash. */
#ifndef C2O_FDT_H
#define C2O_FDT_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct fdt {
    const uint8_t *blob;
    uint32_t size;
    uint32_t off_struct, size_struct;
    uint32_t off_strings, size_strings;
    uint32_t off_rsvmap;
};

/* totalsize from the header, or 0 if the magic is wrong. */
uint32_t fdt_total_size(const void *blob);

/* 0 on success, negative if the blob is not a usable DTB within max_len. */
int fdt_open(struct fdt *f, const void *blob, size_t max_len);

/* Node offsets are >= 0; -1 means not found. start = -1 searches from the
 * beginning; otherwise the search continues after node start. */
int fdt_find_compatible(const struct fdt *f, const char *compat, int start);

/* "/", "/chosen", "/psci", "/memory" (a unit address after '@' may be left
 * out of any path component). */
int fdt_find_path(const struct fdt *f, const char *path);

int fdt_parent(const struct fdt *f, int node);
const char *fdt_node_name(const struct fdt *f, int node);

/* Property value and length, or NULL. */
const void *fdt_prop(const struct fdt *f, int node, const char *name, uint32_t *len);

/* index-th (address, size) pair of "reg" as a CPU physical address: read
 * with the parent's #address-cells / #size-cells, then translated through
 * the "ranges" of every bus up to the root (Devicetree spec v0.4, 2.3.8).
 * A bus with no "ranges" has no CPU address (-1); an empty "ranges" is the
 * identity. The whole region must fit in one window of each bus, and at
 * most 2 address cells are read at each level (no PCI-style 3-cell
 * addresses). 0 on success. */
int fdt_reg(const struct fdt *f, int node, int index, uint64_t *addr, uint64_t *size);

/* The same pair untranslated, in the parent bus's own address space (CPU
 * ids under /cpus, which has no "ranges"). 0 on success. */
int fdt_reg_raw(const struct fdt *f, int node, int index, uint64_t *addr, uint64_t *size);

/* Does the node's "compatible" list contain compat? */
int fdt_is_compatible(const struct fdt *f, int node, const char *compat);

/* index-th entry of "interrupts" in the GIC's 3-cell form (type, number,
 * flags) as a GIC INTID: SPI n = 32 + n, PPI n = 16 + n. The node's
 * interrupt parent (its own or an ancestor's "interrupt-parent") must use
 * #interrupt-cells = 3. *edge (may be NULL) is 1 for edge-triggered flags
 * (1, 2), 0 for level (4, 8). 0 on success. */
int fdt_interrupt(const struct fdt *f, int node, int index, uint32_t *intid, int *edge);

/* index-th entry of the memory reservation block (/memreserve/).
 * 0 on success, -1 past the last entry. */
int fdt_memreserve(const struct fdt *f, int index, uint64_t *addr, uint64_t *size);

/* index-th child of node, or -1. */
int fdt_child(const struct fdt *f, int node, int index);

/* Node whose "phandle" is ph, or -1. */
int fdt_by_phandle(const struct fdt *f, uint32_t ph);

/* MPIDR affinity values ("reg") of the enabled /cpus/cpu nodes, in tree
 * order, at most max of them. Returns how many were stored. */
int fdt_cpu_ids(const struct fdt *f, uint64_t *ids, int max);

uint32_t fdt_be32(const void *p);
#ifdef __cplusplus
}
#endif
#endif
