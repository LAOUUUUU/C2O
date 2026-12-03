/* CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320: what GPT uses,
 * zlib's) and CRC-32C (Castagnoli, reflected 0x82F63B78: c2fs metadata),
 * four bits at a time from 16-entry tables (made by stepping each nibble
 * through the polynomial; tests/host/test_gpt.c checks them against a
 * bit-by-bit reference and the standard check values). Disk lane D2.
 * Our own code. */
#include "gpt.h"

static const uint32_t tab_ieee[16] = {
    0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
    0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
    0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
    0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu,
};
static const uint32_t tab_c[16] = {
    0x00000000u, 0x105ec76fu, 0x20bd8edeu, 0x30e349b1u,
    0x417b1dbcu, 0x5125dad3u, 0x61c69362u, 0x7198540du,
    0x82f63b78u, 0x92a8fc17u, 0xa24bb5a6u, 0xb21572c9u,
    0xc38d26c4u, 0xd3d3e1abu, 0xe330a81au, 0xf36e6f75u,
};

static uint32_t run(const uint32_t *t, uint32_t crc, const void *p, size_t n) {
    const uint8_t *b = p;
    uint32_t c = ~crc;
    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        c = (c >> 4) ^ t[c & 15];
        c = (c >> 4) ^ t[c & 15];
    }
    return ~c;
}

uint32_t crc32_ieee(uint32_t crc, const void *p, size_t n) { return run(tab_ieee, crc, p, n); }
uint32_t crc32c(uint32_t crc, const void *p, size_t n) { return run(tab_c, crc, p, n); }
