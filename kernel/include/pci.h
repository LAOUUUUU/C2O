/* PCI (G-utm part 1, decision 028): configuration space, BARs, capabilities.
 * The pure core (kernel/drivers/pci_core.cpp) reaches configuration space
 * only through struct pci_cfg, so the host tests run it on a model.
 * Sources: ECAM formula (Arm BSA 1.0C), type 0 header offsets (AMD PG213),
 * BAR sizing and the space bits (IEEE 1275 PCI binding rev 2.1), the
 * capability header (virtio 1.3 4.1.4); the bits marked "observed" are our
 * own measurements against QEMU (docs/CLEANROOM.md, boot case pci-observe).
 * Our own code. */
#ifndef C2O_PCI_H
#define C2O_PCI_H
#include <stdint.h>
#include "fdt.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Type 0 header (AMD PG213). Dword access only. */
#define PCI_ID         0x00      /* vendor (low 16), device (high 16) */
#define PCI_CMD_STATUS 0x04      /* Command (low 16, writable), Status (high 16): observed */
#define PCI_CLASS_REV  0x08      /* revision, prog-if, subclass, class (low to high) */
#define PCI_HDR_DWORD  0x0c      /* header type is byte 0x0e */
#define PCI_BAR0       0x10      /* six BARs, 0x10-0x24 */
#define PCI_CAP_PTR    0x34      /* low byte */
#define PCI_INT_DWORD  0x3c      /* line byte 0x3c, pin byte 0x3d: observed */

/* Type 1 (bridge) header (AMD PG213 says where; observed what, boot case
 * bridge-observe, docs/CLEANROOM.md). Two BARs, 0x10 and 0x14. */
#define PCI_BR_BUSES   0x18      /* primary 0x18, secondary 0x19, subordinate 0x1a: observed */
#define PCI_BR_IO      0x1c      /* I/O base bits 7:4, limit bits 15:12 (closed, never used) */
#define PCI_BR_MEM     0x20      /* base bits 15:4, limit bits 31:20 = address bits 31:20: observed */
#define PCI_BR_PF      0x24      /* the same for the prefetchable window; low nibble 1 = 64-bit: observed */
#define PCI_BR_PF_BASE_HI  0x28  /* address bits 63:32 of the prefetchable base: observed */
#define PCI_BR_PF_LIMIT_HI 0x2c  /* and of its limit: observed */
#define PCI_BR_WINDOW_UNIT 0x100000ull   /* windows are whole MiB, the limit inclusive: observed */

#define PCI_CMD_IO      0x0001u  /* observed writable; I/O decoding (IEEE 1275 space 01): never turned on */
#define PCI_CMD_MEMORY  0x0002u  /* observed: memory decoding */
#define PCI_CMD_MASTER  0x0004u  /* observed (P3): bus mastering; written off, a running virtio device stops */
#define PCI_CMD_INTX_OFF 0x0400u /* observed (P3): INTx disable */
#define PCI_STATUS_CAPS 0x0010u  /* observed: a capability list exists (in the Status half) */
#define PCI_STATUS_INTX 0x0008u  /* observed (P3): the function is asserting INTx (Status half) */
#define PCI_HDR_MULTI   0x80u    /* observed: function 0 of a multi-function device */
#define PCI_HDR_TYPE(b) ((b) & 0x7fu)

/* Requester id / unit: bus << 8 | device << 3 | function. */
#define PCI_BDF(b, d, f) ((uint32_t)(b) << 8 | (uint32_t)(d) << 3 | (uint32_t)(f))
#define PCI_BUS(x) ((x) >> 8 & 0xffu)
#define PCI_DEV(x) ((x) >> 3 & 0x1fu)
#define PCI_FN(x)  ((x) & 7u)

struct pci_cfg {
    uint32_t (*read)(void *ctx, uint32_t bdf, uint32_t off);           /* off 4-aligned, < 4096 */
    void (*write)(void *ctx, uint32_t bdf, uint32_t off, uint32_t v);
    void *ctx;
};

enum { PCI_BAR_NONE = 0, PCI_BAR_MEM32, PCI_BAR_MEM64, PCI_BAR_IO, PCI_BAR_BAD };

struct pci_bar {
    uint8_t kind;          /* PCI_BAR_*; the upper half of a 64-bit BAR is NONE */
    uint8_t prefetch;
    uint8_t placed;        /* pci/cpu are valid */
    uint64_t size;         /* a power of two (a window: whole MiB) */
    uint64_t align;        /* a window's alignment; 0 = size (a BAR) */
    uint64_t pci, cpu;     /* bus address and CPU address */
};

#define PCI_MAX_FUNCS 64

struct pci_func {
    uint32_t bdf;
    uint16_t vendor, device;
    uint32_t class_rev;    /* class << 24 | subclass << 16 | prog-if << 8 | revision */
    uint8_t hdr_type;      /* without the multi-function bit */
    uint8_t pin;           /* 1-4 = INTA-INTD, 0 = none */
    uint8_t decode;        /* memory decoding turned on by pci_program */
    uint8_t blocked;       /* behind a bridge that stays off (set by pci_assign) */
    uint16_t up;           /* 1 + index of the bridge it sits behind, 0 = first bus */
    struct pci_bar bar[6]; /* bridges: 0-1 only */
    /* Bridges (hdr_type 1): */
    uint8_t sec, sub;      /* secondary and subordinate bus, 0 if it got none */
    uint8_t win_cap[2];    /* memory / prefetchable window: 0 none, 1 32-bit, 2 64-bit */
    struct pci_bar win[2]; /* the two windows, sized and placed by pci_assign */
};

/* The functions on one bus, in device/function order: function 0 of every
 * device, and functions 1-7 only when function 0 says the device has more.
 * A function whose vendor reads 0xffff is absent. Returns how many were
 * stored (at most max). */
int pci_scan_bus(const struct pci_cfg *c, uint32_t bus, struct pci_func *out, int max);

/* Every function from bus `first` down: the bus is scanned, then each
 * bridge on it, in order, is given the next free bus number as its
 * secondary (depth first) and the subordinate `last` while what is behind
 * it is scanned, then the deepest bus found. Every bridge on a bus (stored
 * or past `max`) gets its old numbers cleared before any is given new
 * ones, so stale numbers never claim a bus; if one stays stuck with
 * numbers, no bus numbers are given out from then on. A bridge whose
 * numbers don't stick, or that comes when the buses up to `last` are used
 * up, gets sec = 0 and nothing behind it is scanned. A function's `up` names its bridge; bridges come before what is
 * behind them. Returns how many were stored (at most max). */
int pci_enumerate(const struct pci_cfg *c, uint32_t first, uint32_t last, struct pci_func *out, int max);

/* Size the BARs of a type 0 function. Memory and I/O decoding are turned
 * off first and left off (pci_program turns memory decoding back on); the
 * other Command bits and every BAR's old value are put back. A memory BAR
 * whose size isn't a power of two, or a 64-bit BAR in the last slot, is
 * PCI_BAR_BAD; I/O BARs are never BAD (unused; size 0 if odd; a BAR that
 * decodes 16 bits only is sized in 16 bits). Bridges have BARs 0-1 only,
 * and their windows are probed (win_cap); other header types get none.
 * 0 on success, -1 if any BAR is BAD. */
int pci_size_bars(const struct pci_cfg *c, struct pci_func *f);

/* Bus addresses from the host bridge's windows: one cursor per window. */
struct pci_alloc {
    struct fdt_pci_window w[4];
    uint64_t next[4];      /* next free bus address in each window */
    int n;
};
void pci_alloc_init(struct pci_alloc *a, const struct fdt_pci_window *w, int n);

/* Place every memory BAR of fs[0..n) (I/O BARs are left unplaced: modern
 * virtio needs none). Not reentrant (the kernel holds pci_lock).
 * - Behind a bridge (up != 0), BARs go in the bridge's windows: a
 *   prefetchable one in its prefetchable window when it has one, any
 *   other in its memory window (32-bit). Each window is sized from what it
 *   holds (whole MiB, aligned to at least 1 MiB and to its largest item);
 *   a prefetchable window is 64-bit only if the bridge can be and all it
 *   holds is 64-bit.
 * - On the first bus the BARs and the bridges' windows are placed in the
 *   host bridge's windows, the largest alignment first, each aligned. A
 *   32-bit BAR or window goes only in a 32-bit window below 4 GiB; a 64-bit
 *   one in a 64-bit window when one fits, else a 32-bit one; nothing that
 *   isn't prefetchable goes in a prefetchable window.
 * - What a window holds is placed with it. A bridge whose own BARs aren't
 *   all placed stays off: its windows are dropped and everything behind it
 *   is `blocked`.
 * Returns how many memory BARs found no room. */
int pci_assign(struct pci_alloc *a, struct pci_func *fs, int n);

/* Turn memory and I/O decoding off; then, for a type 0 or 1 function that
 * isn't blocked and whose memory BARs were all placed (none BAD), write
 * the BARs and turn memory decoding back on. A bridge's windows are written
 * as placed, or closed (base above limit), and its I/O window is closed,
 * whether it goes on or not. Other header types stay off. I/O decoding is
 * never turned on. Returns 1 if memory decoding is on. */
int pci_program(const struct pci_cfg *c, struct pci_func *f);

/* INTx through bridges (observed, docs/CLEANROOM.md): the first-bus
 * function above fs[i] (*top, an index into fs) and the pin its INTx
 * arrives on there. Each bridge on the way turns pin p of a function at
 * device d on its secondary bus into ((p - 1 + d) mod 4) + 1. 0, or -1
 * (i out of range, no pin, an `up` that isn't an earlier bridge). */
int pci_intx_route(const struct pci_func *fs, int n, int i, int *top, uint8_t *pin);

/* The capability after the one at offset `at` (0 = the first), *id its ID.
 * Pointers below 0x40 or not 4-aligned end the list (strict: the low bits
 * are not masked off); so does the first pointer seen twice (a loop), so
 * chained calls end within 48 steps. Returns its offset, or 0. */
uint32_t pci_cap_next(const struct pci_cfg *c, uint32_t bdf, uint32_t at, uint8_t *id);

/* Kernel side (kernel/drivers/pci.cpp). */
#ifdef C2O_KERNEL
#include "irq.h"
void pci_init(const struct fdt *f);
int pci_count(void);
const struct pci_func *pci_get(int i);
/* Unlocked dword access. A read-modify-write of the Command register by
 * drivers (bus mastering, P3) needs a helper under pci_lock first. */
uint32_t pci_cfg_read(uint32_t bdf, uint32_t off);
void pci_cfg_write(uint32_t bdf, uint32_t off, uint32_t v);
/* Map a placed memory BAR of a decoding function; its virtual address, or 0. */
uintptr_t pci_bar_map(const struct pci_func *f, int bar);
/* The host bridge's configuration space, for the pure helpers. */
const struct pci_cfg *pci_kcfg(void);
/* Bus mastering on for function i and every bridge above it (a Command
 * read-modify-write under pci_lock). Before a device's DRIVER_OK. 0 or -1. */
int pci_set_master(int i);
/* Bus mastering and INTx off again for function i only (bridges stay on). */
void pci_clear_master(int i);
/* Share the INTx line of function i (pci_intx_route, then the host
 * bridge's interrupt-map): h(ctx) is called on every interrupt of that
 * line, with every other function on it, so it must check its own device.
 * INTx disable is cleared on the function. Thread context, never removed.
 * *intid gets the line. 0, or -1 (no pin, no route, no map entry, full, or
 * an edge-triggered line, which can't be shared without losing interrupts,
 * already in use). */
int pci_intx_register(int i, irq_handler h, void *ctx, uint32_t *intid);
/* MSI-X for function i (P4, msi.h): how many SPIs could still be had for
 * its messages (0: no frame for it), and one vector: entry `e` of its table
 * (mapped at `table`) aimed at a new SPI whose handler is h(ctx), left
 * masked. *spi gets the INTID. Thread context, never taken back. */
uint32_t pci_msi_free(int i);
int pci_msi_take(int i, uintptr_t table, uint32_t e, irq_handler h, void *ctx, uint32_t *spi);
/* pci_cap_next on the host bridge's configuration space. */
uint32_t pci_cap_next_k(uint32_t bdf, uint32_t at, uint8_t *id);
#endif

#ifdef __cplusplus
}
#endif
#endif
