// fw_cfg's pure parts: the file directory and the DMA access structure.
// Written from QEMU's docs/specs/fw_cfg.rst (QEMU 11.1). No library calls:
// built into the kernel and into tests/host/test_fwcfg.c. Our own code.
#include "fwcfg.h"

extern "C" uint32_t fwcfg_be32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
           static_cast<uint32_t>(p[2]) << 8 | p[3];
}

extern "C" int fwcfg_dir_entry(const uint8_t ent[FWCFG_DIR_ENTRY], const char *name, uint16_t *key,
                               uint32_t *size) {
    uint16_t k = static_cast<uint16_t>(ent[4] << 8 | ent[5]);
    const uint8_t *n = ent + 8;
    int len = 0;
    while (len < FWCFG_NAME_MAX && n[len]) len++;
    if (k < FWCFG_FILE_FIRST || len == FWCFG_NAME_MAX) return -1;
    for (int i = 0; i <= len; i++)            // the NUL must match too
        if (static_cast<uint8_t>(name[i]) != n[i]) return 0;
    *key = k;
    *size = fwcfg_be32(ent);
    return 1;
}

extern "C" int fwcfg_dir_find(const uint8_t *dir, size_t len, const char *name, uint16_t *key, uint32_t *size) {
    if (!dir || !name || !name[0] || len < 4) return -1;
    uint64_t count = fwcfg_be32(dir), fit = (len - 4) / FWCFG_DIR_ENTRY;
    if (count > fit) count = fit;
    for (uint64_t i = 0; i < count; i++)
        if (fwcfg_dir_entry(dir + 4 + i * FWCFG_DIR_ENTRY, name, key, size) == 1) return 0;
    return -1;
}

extern "C" void fwcfg_dma_encode(uint8_t out[16], uint32_t control, uint32_t length, uint64_t addr) {
    for (int i = 0; i < 4; i++) {
        out[i] = static_cast<uint8_t>(control >> (24 - 8 * i));
        out[4 + i] = static_cast<uint8_t>(length >> (24 - 8 * i));
    }
    for (int i = 0; i < 8; i++) out[8 + i] = static_cast<uint8_t>(addr >> (56 - 8 * i));
}
