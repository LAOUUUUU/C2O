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

#define PCI_CMD_IO      0x0001u  /* observed writable; I/O decoding (IEEE 1275 space 01): never turned on */
#define PCI_CMD_MEMORY  0x0002u  /* observed: memory decoding */
#define PCI_STATUS_CAPS 0x0010u  /* observed: a capability list exists (in the Status half) */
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
    uint64_t size;         /* a power of two */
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
    struct pci_bar bar[6];
};

/* The functions on one bus, in device/function order: function 0 of every
 * device, and functions 1-7 only when function 0 says the device has more.
 * A function whose vendor reads 0xffff is absent. Returns how many were
 * stored (at most max). */
int pci_scan_bus(const struct pci_cfg *c, uint32_t bus, struct pci_func *out, int max);

/* Size the BARs of a type 0 function. Memory and I/O decoding are turned
 * off first and left off (pci_program turns memory decoding back on); the
 * other Command bits and every BAR's old value are put back. A memory BAR
 * whose size isn't a power of two, or a 64-bit BAR in the last slot, is
 * PCI_BAR_BAD; I/O BARs are never BAD (unused; size 0 if odd; a BAR that
 * decodes 16 bits only is sized in 16 bits). Type 1 (bridges) and others
 * get no BARs here (P2). 0 on success, -1 if any BAR is BAD. */
int pci_size_bars(const struct pci_cfg *c, struct pci_func *f);

/* Bus addresses from the host bridge's windows: one cursor per window. */
struct pci_alloc {
    struct fdt_pci_window w[4];
    uint64_t next[4];      /* next free bus address in each window */
    int n;
};
void pci_alloc_init(struct pci_alloc *a, const struct fdt_pci_window *w, int n);

/* Place every memory BAR of fs[0..n) (I/O BARs are left unplaced: modern
 * virtio needs none), the largest first so each lands aligned to its size
 * with no gaps. A 32-bit BAR goes only in a 32-bit window; a 64-bit one in
 * a 64-bit window when one fits, else a 32-bit one; a BAR that isn't
 * prefetchable never goes in a prefetchable window. Returns how many
 * memory BARs found no room. */
int pci_assign(struct pci_alloc *a, struct pci_func *fs, int n);

/* Turn memory and I/O decoding off; then, for a type 0 function whose
 * memory BARs were all placed (none BAD), write the BARs and turn memory
 * decoding back on. Other header types stay off (bridges: P2). I/O
 * decoding is never turned on. Returns 1 if memory decoding is on. */
int pci_program(const struct pci_cfg *c, struct pci_func *f);

/* The capability after the one at offset `at` (0 = the first), *id its ID.
 * Pointers below 0x40 or not 4-aligned end the list (strict: the low bits
 * are not masked off); so does the first pointer seen twice (a loop), so
 * chained calls end within 48 steps. Returns its offset, or 0. */
uint32_t pci_cap_next(const struct pci_cfg *c, uint32_t bdf, uint32_t at, uint8_t *id);

/* Kernel side (kernel/drivers/pci.cpp). */
#ifdef C2O_KERNEL
void pci_init(const struct fdt *f);
int pci_count(void);
const struct pci_func *pci_get(int i);
/* Unlocked dword access. A read-modify-write of the Command register by
 * drivers (bus mastering, P3) needs a helper under pci_lock first. */
uint32_t pci_cfg_read(uint32_t bdf, uint32_t off);
void pci_cfg_write(uint32_t bdf, uint32_t off, uint32_t v);
/* Map a placed memory BAR of a decoding function; its virtual address, or 0. */
uintptr_t pci_bar_map(const struct pci_func *f, int bar);
/* pci_cap_next on the host bridge's configuration space. */
uint32_t pci_cap_next_k(uint32_t bdf, uint32_t at, uint8_t *id);
#endif

#ifdef __cplusplus
}
#endif
#endif
