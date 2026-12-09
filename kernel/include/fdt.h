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

/* ---- PCI host bridges (G-utm, decision 028) ----
 * Sources: IEEE 1275 PCI Bus Binding rev 2.1 (the 3-cell PCI address:
 * phys.hi = npt000ss bbbbbbbb dddddfff rrrrrrrr, ss = space code, p =
 * prefetchable), Devicetree spec v0.4 2.3.8 (ranges) and 2.4.3 (nexus
 * nodes, interrupt-map), and QEMU 11.1's own dumped trees (msi-map). */
#define FDT_PCI_IO    1u           /* ss = 01 */
#define FDT_PCI_MEM32 2u           /* ss = 10 */
#define FDT_PCI_MEM64 3u           /* ss = 11 */

struct fdt_pci_window {
    uint32_t space;                /* FDT_PCI_IO / MEM32 / MEM64 */
    uint32_t prefetch;             /* 1 if the p bit is set */
    uint64_t pci, cpu, size;       /* PCI bus address, CPU address, length */
};

/* The windows in host's "ranges", the CPU side translated through every
 * bus above host as fdt_reg does. host must have #address-cells = 3 and
 * #size-cells 1 or 2. Entries of space 0 (configuration), aliased ones (t
 * bit) and ones with the must-be-zero bits 28:26 set are skipped.
 * Returns how many were stored (at most max), or -1 if "ranges" is
 * missing or damaged, or a window wraps or has no CPU address. */
int fdt_pci_windows(const struct fdt *f, int host, struct fdt_pci_window *w, int max);

/* host's "bus-range" (first, last), 0-255 when absent. 0 on success,
 * -1 if damaged (wrong length, last < first, last > 255). */
int fdt_pci_bus_range(const struct fdt *f, int host, uint32_t *first, uint32_t *last);

/* The INTx line of a function on host's bus: phys_hi = bus << 16 |
 * device << 11 | function << 8, pin 1-4 (INTA-INTD). The key (phys_hi,
 * 0, 0, pin) is ANDed with "interrupt-map-mask" (all ones when absent) and
 * looked up in "interrupt-map" (child unit address in host's
 * #address-cells, child specifier in host's #interrupt-cells, which must be
 * 1; parent phandle; parent unit address in the parent's #address-cells, 0
 * when absent; parent specifier in its #interrupt-cells). The parent must
 * be an "interrupt-controller" with 3 interrupt cells, decoded as the GIC
 * (as fdt_interrupt; C2O knows no other controller). The caller applies the
 * bridge swizzle. Fails closed: an entry that can't be parsed (unknown
 * phandle, bad cell counts, cut short) anywhere before the match fails the
 * lookup. 0 on success. */
int fdt_pci_intx(const struct fdt *f, int host, uint32_t phys_hi, uint32_t pin,
                 uint32_t *intid, int *edge);

/* The MSI controller of requester id rid (bus << 8 | device << 3 |
 * function) under host. "msi-map" entries are (rid-base, controller
 * phandle, msi-base, length), 4 cells each; rid is first ANDed with
 * "msi-map-mask" (all ones when absent) and *id = msi-base + (rid -
 * rid-base); a rid outside every entry has no controller (no fallback).
 * Without "msi-map", a one-phandle "msi-parent" gives the controller and
 * *id = rid (rid must be below 0x10000). The controller must have "msi-controller".
 * 0 on success, -1 if rid has no controller. */
int fdt_pci_msi(const struct fdt *f, int host, uint32_t rid, int *ctrl, uint32_t *id);

uint32_t fdt_be32(const void *p);
#ifdef __cplusplus
}
#endif
#endif
