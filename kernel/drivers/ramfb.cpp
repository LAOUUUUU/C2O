// QEMU ramfb (G1): a linear XRGB8888 frame in guest RAM that QEMU shows
// once the guest writes its address and mode to the fw_cfg file etc/ramfb.
// The frame comes from the display carve-out (physically contiguous).
// There is no vsync and nothing to flush: QEMU reads the RAM when it
// refreshes or takes a screendump. Fallback when there is no virtio-gpu.
// Our own code.
#include "display.h"
#include "fwcfg.h"
#include "kernel.h"
#include "vm.h"

namespace {

display_dev dev;
uint16_t key;

int write_mode(uint32_t w, uint32_t h) {
    uint8_t cfg[RAMFB_CFG_SIZE];
    uint32_t stride = w * 4;
    if (static_cast<uint64_t>(stride) * h > dev.frame_bytes) return -1;
    if (ramfb_cfg_encode(cfg, dev.frame_phys, w, h, stride) != 0) return -1;
    if (fwcfg_write(key, cfg, sizeof cfg) != 0) return -1;
    dev.width = w;
    dev.height = h;
    dev.stride = stride;
    return 0;
}

int flush(display_dev *, const display_rect *, int) { return 0; }
int set_mode(display_dev *, uint32_t w, uint32_t h) { return write_mode(w, h); }

const display_ops ops = { flush, set_mode, nullptr, nullptr, nullptr };

}  // namespace

// Start ramfb at w x h with room for at least cap bytes. 0 if it became
// the primary display.
extern "C" int ramfb_start(const struct fdt *f, uint32_t w, uint32_t h, uint64_t cap) {
    uint32_t size;
    if (fwcfg_init(f) != 0 || fwcfg_find(RAMFB_FILE, &key, &size) != 0) return -1;
    if (size != RAMFB_CFG_SIZE) {
        kprintf("c2o: ramfb: %s is %u bytes, want %u\n", RAMFB_FILE, size, RAMFB_CFG_SIZE);
        return -1;
    }
    uint64_t need = static_cast<uint64_t>(w) * h * 4;
    if (cap < need) cap = need;
    uint64_t phys;
    if (display_carve(cap, &phys) != 0) {
        kprintf("c2o: ramfb: no %lu KiB of contiguous memory for the frame\n", (unsigned long)(cap >> 10));
        return -1;
    }
    dev.name = "ramfb";
    dev.ops = &ops;
    dev.frame = reinterpret_cast<uint8_t *>(phys_to_virt(phys));
    dev.frame_phys = phys;
    dev.frame_bytes = cap;
    if (write_mode(w, h) != 0) {
        kprintf("c2o: ramfb: mode %ux%u refused\n", w, h);
        display_carve_free(phys, cap);
        return -1;
    }
    return display_register(&dev, 10);
}
