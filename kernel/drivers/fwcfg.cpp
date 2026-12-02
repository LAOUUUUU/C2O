// QEMU fw_cfg over MMIO, DMA interface only for data (G1). Written from
// QEMU's docs/specs/fw_cfg.rst (QEMU 11.1, read 2026-12-01): selector at +8
// (16-bit, big-endian), DMA address at +16 (64-bit, big-endian; writing the
// low half at +20 starts the operation), FWCfgDmaAccess all big-endian with
// control first. The device is found from the DTB ("qemu,fw-cfg-mmio").
// Boot and mode changes only; one spinlock guards the DMA structure.
// Our own code.
#include "fwcfg.h"
#include "fdt.h"
#include "kernel.h"
#include "mmio.h"
#include "spinlock.h"
#include "vm.h"

namespace {

constexpr uint8_t LOCK_RANK_FWCFG = 44;   // nests nothing; under no other display lock
spinlock lock = SPINLOCK_INIT("fwcfg", LOCK_RANK_FWCFG);
uintptr_t base;
bool ready;

// The DMA structure and a bounce buffer, in the kernel image (linear map,
// so virt_to_phys gives their physical address).
alignas(64) volatile uint8_t access[16];
alignas(64) uint8_t bounce[64];

inline void mmio_write16(uintptr_t addr, uint16_t v) {
    __asm__ volatile("strh %w0, [%1]" : : "r"(v), "r"(addr) : "memory");
}

inline uint64_t phys_of(const volatile void *p) {
    return virt_to_phys(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)));
}

// One DMA operation, polled. Lock held. 0, or -1 on an error or no answer.
int dma(uint32_t control, uint32_t len, uint64_t addr) {
    uint8_t enc[16];
    fwcfg_dma_encode(enc, control, len, addr);
    for (int i = 0; i < 16; i++) access[i] = enc[i];
    uint64_t a = phys_of(access);
    __asm__ volatile("dsb sy" ::: "memory");   // structure and data before the doorbell
    mmio_write32(base + FWCFG_DMA, __builtin_bswap32(static_cast<uint32_t>(a >> 32)));
    mmio_write32(base + FWCFG_DMA + 4, __builtin_bswap32(static_cast<uint32_t>(a)));
    for (int spin = 0; spin < 10000000; spin++) {
        __asm__ volatile("dsb sy" ::: "memory");
        uint8_t c[4] = { access[0], access[1], access[2], access[3] };
        uint32_t ctl = fwcfg_be32(c);
        if (ctl & FWCFG_DMA_ERROR) return -1;
        if (!ctl) return 0;
    }
    return -1;
}

}  // namespace

extern "C" int fwcfg_init(const struct fdt *f) {
    if (ready) return 0;
    int node = fdt_find_compatible(f, "qemu,fw-cfg-mmio", -1);
    uint64_t addr, size;
    if (node < 0 || fdt_reg(f, node, 0, &addr, &size) != 0 || size < 0x18) return -1;
    base = ioremap(addr, size);
    if (!base) return -1;
    uint64_t flags = spin_lock_irqsave(&lock);
    mmio_write16(base + FWCFG_SELECTOR, __builtin_bswap16(FWCFG_KEY_SIGNATURE));
    uint32_t sig = mmio_read32(base + FWCFG_DATA);          // "QEMU", string order
    mmio_write16(base + FWCFG_SELECTOR, __builtin_bswap16(FWCFG_KEY_ID));
    uint32_t id = mmio_read32(base + FWCFG_DATA);           // little-endian u32
    uint64_t dsig = __builtin_bswap64(mmio_read64(base + FWCFG_DMA));
    spin_unlock_irqrestore(&lock, flags);
    if (sig != 0x554d4551u) return -1;
    if (!(id & FWCFG_ID_DMA) || dsig != FWCFG_DMA_SIGNATURE) {
        kprintf("c2o: fw_cfg at %p has no DMA interface\n", (void *)addr);
        return -1;
    }
    ready = true;
    kprintf("c2o: fw_cfg at %p (dma)\n", (void *)addr);
    return 0;
}

extern "C" int fwcfg_find(const char *name, uint16_t *key, uint32_t *size) {
    if (!ready) return -1;
    int found = -1;
    uint64_t flags = spin_lock_irqsave(&lock);
    if (dma(static_cast<uint32_t>(FWCFG_KEY_FILE_DIR) << 16 | FWCFG_DMA_SELECT | FWCFG_DMA_READ, 4,
            phys_of(bounce)) == 0) {
        uint32_t count = fwcfg_be32(bounce);
        if (count > 4096) count = 4096;
        for (uint32_t i = 0; i < count && found < 0; i++) {
            if (dma(FWCFG_DMA_READ, FWCFG_DIR_ENTRY, phys_of(bounce)) != 0) break;
            if (fwcfg_dir_entry(bounce, name, key, size) == 1) found = 0;
        }
    }
    spin_unlock_irqrestore(&lock, flags);
    return found;
}

extern "C" int fwcfg_write(uint16_t key, const void *data, uint32_t len) {
    if (!ready || len > sizeof bounce || key < FWCFG_FILE_FIRST) return -1;
    uint64_t flags = spin_lock_irqsave(&lock);
    memcpy(bounce, data, len);
    int r = dma(static_cast<uint32_t>(key) << 16 | FWCFG_DMA_SELECT | FWCFG_DMA_WRITE, len, phys_of(bounce));
    spin_unlock_irqrestore(&lock, flags);
    return r;
}

extern "C" int fwcfg_read(uint16_t key, void *data, uint32_t len) {
    if (!ready || len > sizeof bounce) return -1;
    uint64_t flags = spin_lock_irqsave(&lock);
    int r = dma(static_cast<uint32_t>(key) << 16 | FWCFG_DMA_SELECT | FWCFG_DMA_READ, len, phys_of(bounce));
    if (r == 0) memcpy(data, bounce, len);
    spin_unlock_irqrestore(&lock, flags);
    return r;
}
