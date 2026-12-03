// The ramfb configuration file (etc/ramfb): be64 address, be32 fourcc,
// flags, width, height, stride. Layout from research/desktop/
// EXTERNAL-gpu-display.md, confirmed by our screendumps. Pure; built into
// the kernel and into tests/host/test_fwcfg.c. Our own code.
#include "display.h"
#include "fwcfg.h"

namespace {
void be32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = static_cast<uint8_t>(v >> (24 - 8 * i));
}
}  // namespace

extern "C" int ramfb_cfg_encode(uint8_t out[RAMFB_CFG_SIZE], uint64_t addr, uint32_t w, uint32_t h,
                                uint32_t stride) {
    if (w < DISPLAY_MIN_SIDE || h < DISPLAY_MIN_SIDE || w > DISPLAY_MAX_SIDE || h > DISPLAY_MAX_SIDE) return -1;
    if (stride % 4 || stride < w * 4 || stride > 4 * DISPLAY_MAX_SIDE * 4) return -1;
    uint64_t bytes = static_cast<uint64_t>(stride) * h;
    if (!addr || addr > ~0ull - bytes) return -1;
    for (int i = 0; i < 8; i++) out[i] = static_cast<uint8_t>(addr >> (56 - 8 * i));
    be32(out + 8, RAMFB_FOURCC_XRGB8888);
    be32(out + 12, 0);
    be32(out + 16, w);
    be32(out + 20, h);
    be32(out + 24, stride);
    return 0;
}
