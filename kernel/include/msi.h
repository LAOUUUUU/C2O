/* Message-signalled interrupts (G-utm P4, decision 028): MSI-X vectors
 * raised as SPIs through a GICv2m frame ("arm,gic-v2m-frame"), which is
 * what QEMU gives under Apple's HVF (no ITS there). The pure half
 * (msi_core.cpp) is host-tested by tests/host/test_pci.c; the frame's
 * driver is kernel/drivers/gicv2m.cpp. An MSI is a memory write (Arm BSA
 * E.4) and a table entry is address, data and a mask bit (AMD PG195); the
 * numbers marked "observed" are our own measurements against QEMU
 * (docs/CLEANROOM.md, boot case msix-observe). Our own code. */
#ifndef C2O_MSI_H
#define C2O_MSI_H
#include <stdint.h>
#include "pci.h"
#ifdef __cplusplus
extern "C" {
#endif

/* One table entry (AMD PG195), 32-bit accesses. */
#define MSIX_ENTRY_BYTES 16u
#define MSIX_ADDR_LO 0u
#define MSIX_ADDR_HI 4u
#define MSIX_DATA    8u
#define MSIX_CONTROL 12u
#define MSIX_MASKED  1u        /* vector control bit 0: no message while set */

/* The capability (observed): its id, and in its first dword the table's
 * last index and the two writable bits; dword +4 is the table's BAR (bits
 * 2:0) and offset (the rest), dword +8 the same for the pending bits,
 * which C2O doesn't use. */
#define PCI_CAP_MSIX     0x11u
#define PCI_MSIX_LAST(d) ((d) >> 16 & 0x7ffu)
#define PCI_MSIX_HOLD    0x40000000u   /* every vector held back while set */
#define PCI_MSIX_ENABLE  0x80000000u   /* messages instead of INTx */

/* The GICv2m frame (observed). */
#define V2M_TYPER     0x008u   /* first SPI << 16 | how many */
#define V2M_SETSPI    0x040u   /* a write of an SPI's INTID raises it (Arm SBSA 3.1) */
#define V2M_FRAME_MIN 0x1000u

/* A function's MSI-X capability, checked. */
struct pci_msix {
    uint32_t at;               /* the capability's offset, 0 = none */
    uint32_t vectors;          /* entries in the table, 1-2048 */
    uint32_t bar, off;         /* where the table is */
};

/* The first MSI-X capability of f: 0 and *m, or -1 (none, or its table
 * isn't wholly inside a placed memory BAR of f). Changes nothing. */
int pci_msix_find(const struct pci_cfg *c, const struct pci_func *f, struct pci_msix *m);
/* MSI-X on (every vector as its own mask bit says) or off. */
void pci_msix_enable(const struct pci_cfg *c, uint32_t bdf, const struct pci_msix *m, int on);

/* The SPIs a GICv2m frame can raise, from its type register: 0, or -1 if
 * they aren't all SPIs (INTIDs 32-1019) or there are none. */
int v2m_range(uint32_t typer, uint32_t *first, uint32_t *count);

/* Which vector a device's configuration change and each of its queues get:
 * one each when the table and the free SPIs allow, else one for all, else
 * none (0: use INTx). */
#define MSI_PLAN_QUEUES 8
struct msi_plan {
    uint32_t vectors;                     /* 0, 1 or 1 + queues */
    uint8_t config, queue[MSI_PLAN_QUEUES];
};
void msi_plan_make(uint32_t queues, uint32_t table, uint32_t spis, struct msi_plan *p);

/* Kernel side (kernel/drivers/gicv2m.cpp), called under pci_lock (thread
 * context). SPIs are given out once and never taken back, like INTx lines. */
#ifdef C2O_KERNEL
#include "irq.h"
/* Find the host bridge's MSI controller; nothing happens without a frame. */
void msi_init(const struct fdt *f, int host);
/* SPIs left for the requester bdf: 0 if its messages don't go to the frame. */
uint32_t msi_free(uint32_t bdf);
/* The next SPI, edge-triggered, with its handler registered: its INTID in
 * *spi and the message that raises it (*addr, a bus address, and the INTID
 * as data). 0 or -1. */
int msi_take(uint32_t bdf, irq_handler h, void *ctx, uint32_t *spi, uint64_t *addr);
#endif

#ifdef __cplusplus
}
#endif
#endif
