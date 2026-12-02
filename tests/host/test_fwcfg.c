/* Host tests for the pure fw_cfg and ramfb parts (kernel/drivers/
 * fwcfg_dir.cpp, ramfb_cfg.cpp): directory entries and lookups, damaged and
 * truncated directories (300,000 mutated ones under ASan), the DMA
 * structure's byte order, and the ramfb configuration with its limits.
 * Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "../../kernel/drivers/fwcfg.h"

static void put_be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static void entry(uint8_t *e, uint32_t size, uint16_t key, const char *name) {
    memset(e, 0, 64);
    put_be32(e, size);
    e[4] = key >> 8;
    e[5] = key & 0xff;
    memcpy(e + 8, name, strlen(name));
}

static size_t make_dir(uint8_t *buf, uint32_t count) {
    put_be32(buf, count);
    entry(buf + 4, 4096, 0x20, "bootorder");
    entry(buf + 4 + 64, 28, 0x27, "etc/ramfb");
    entry(buf + 4 + 128, 12, 0x28, "etc/ramfbx");
    return 4 + 64 * 3;
}

static void test_dir(void) {
    uint8_t dir[4 + 64 * 3];
    uint16_t key = 0;
    uint32_t size = 0;
    size_t len = make_dir(dir, 3);
    CHECK(fwcfg_dir_find(dir, len, "etc/ramfb", &key, &size) == 0 && key == 0x27 && size == 28);
    CHECK(fwcfg_dir_find(dir, len, "etc/ramfbx", &key, &size) == 0 && key == 0x28 && size == 12);
    CHECK(fwcfg_dir_find(dir, len, "bootorder", &key, &size) == 0 && key == 0x20);
    CHECK(fwcfg_dir_find(dir, len, "etc/ram", &key, &size) == -1);
    CHECK(fwcfg_dir_find(dir, len, "", &key, &size) == -1);
    /* The count limits the search, even with more bytes. */
    put_be32(dir, 1);
    CHECK(fwcfg_dir_find(dir, len, "etc/ramfb", &key, &size) == -1);
    /* A count bigger than the bytes: only whole entries inside len. */
    put_be32(dir, 1000000);
    CHECK(fwcfg_dir_find(dir, len, "etc/ramfbx", &key, &size) == 0);
    CHECK(fwcfg_dir_find(dir, len - 1, "etc/ramfbx", &key, &size) == -1);
    CHECK(fwcfg_dir_find(dir, 3, "etc/ramfb", &key, &size) == -1);
    CHECK(fwcfg_dir_find(0, 100, "etc/ramfb", &key, &size) == -1);
    /* Bad entries are skipped: a key below the file range, no NUL. */
    make_dir(dir, 3);
    dir[4 + 64 + 4] = 0;
    dir[4 + 64 + 5] = 0x1f;
    CHECK(fwcfg_dir_find(dir, len, "etc/ramfb", &key, &size) == -1);
    CHECK(fwcfg_dir_entry(dir + 4 + 64, "etc/ramfb", &key, &size) == -1);
    make_dir(dir, 3);
    memset(dir + 4 + 64 + 8, 'a', 56);
    CHECK(fwcfg_dir_entry(dir + 4 + 64, "etc/ramfb", &key, &size) == -1);
    CHECK(fwcfg_dir_find(dir, len, "etc/ramfbx", &key, &size) == 0 && key == 0x28);
    /* A 55-character name fits exactly; a longer wanted name never matches. */
    char longname[56];
    memset(longname, 'n', 55);
    longname[55] = 0;
    entry(dir + 4, 7, 0x30, longname);
    CHECK(fwcfg_dir_find(dir, len, longname, &key, &size) == 0 && key == 0x30 && size == 7);
    CHECK(fwcfg_dir_find(dir, len, "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn", &key, &size) == -1);

    /* Mutated directories in exact-size heap buffers. */
    srand(11);
    for (int round = 0; round < 300000; round++) {
        size_t n = (size_t)(rand() % (int)sizeof dir) + 1;
        uint8_t *b = malloc(n);
        make_dir(dir, 3);
        memcpy(b, dir, n);
        for (int k = rand() % 6; k > 0; k--) b[rand() % n] ^= (uint8_t)(1 + rand() % 255);
        uint16_t k2 = 0;
        uint32_t s2 = 0;
        if (fwcfg_dir_find(b, n, "etc/ramfb", &k2, &s2) == 0) CHECK(k2 >= 0x20);
        free(b);
    }
}

static void test_dma(void) {
    uint8_t s[16];
    fwcfg_dma_encode(s, 0x00270018, 28, 0x0000000041234560ull);
    static const uint8_t want[16] = { 0x00, 0x27, 0x00, 0x18, 0, 0, 0, 28,
                                      0, 0, 0, 0, 0x41, 0x23, 0x45, 0x60 };
    CHECK(memcmp(s, want, 16) == 0);
    CHECK(fwcfg_be32(want) == 0x00270018);
}

static void test_ramfb(void) {
    uint8_t c[RAMFB_CFG_SIZE];
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 1280, 800, 5120) == 0);
    static const uint8_t want[RAMFB_CFG_SIZE] = {
        0, 0, 0, 0, 0x48, 0, 0, 0,          /* addr */
        0x34, 0x32, 0x52, 0x58,              /* fourcc XR24 */
        0, 0, 0, 0,                          /* flags */
        0, 0, 0x05, 0x00,                    /* width 1280 */
        0, 0, 0x03, 0x20,                    /* height 800 */
        0, 0, 0x14, 0x00 };                  /* stride 5120 */
    CHECK(memcmp(c, want, sizeof want) == 0);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 16, 16, 64) == 0);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 4096, 4096, 16384) == 0);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 15, 16, 64) == -1);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 16, 15, 64) == -1);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 4097, 16, 16388) == -1);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 16, 4097, 64) == -1);
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 100, 100, 396) == -1);   /* stride too small */
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 100, 100, 402) == -1);   /* not a multiple of 4 */
    CHECK(ramfb_cfg_encode(c, 0x48000000ull, 100, 100, 1u << 20) == -1);   /* absurd stride */
    CHECK(ramfb_cfg_encode(c, 0, 100, 100, 400) == -1);
    CHECK(ramfb_cfg_encode(c, ~0ull - 1000, 100, 100, 400) == -1);    /* wraps */
}

int main(void) {
    test_dir();
    test_dma();
    test_ramfb();
    CHECK_DONE("test_fwcfg");
}
