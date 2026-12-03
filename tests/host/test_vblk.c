/* Host tests for the pure parts of the disk lane's D1 (decision 027):
 * the virtio-blk protocol (kernel/blk/vblk_proto.c: features, config,
 * request headers, status) and the block-device rules (kernel/blk/blk_core.c:
 * which byte ranges a raw device read or write may touch). Facts from the
 * VIRTIO 1.3 specification, section 5.2. Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "blk.h"
#include "c2o_abi.h"
#include "check.h"

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

/* A config space as QEMU fills it: capacity, size_max, seg_max, geometry,
 * blk_size, topology, writeback. */
static void cfg_make(uint8_t *c, uint64_t sectors, uint32_t size_max, uint32_t seg_max, uint32_t blk, uint8_t wb) {
    memset(c, 0, VBLK_CFG_BYTES);
    put64(c + 0, sectors);
    put32(c + 8, size_max);
    put32(c + 12, seg_max);
    put32(c + 20, blk);
    c[32] = wb;
}

static void test_features(void) {
    uint64_t w = vblk_features_want();
    CHECK(w & (1ull << 1));      /* SIZE_MAX */
    CHECK(w & (1ull << 2));      /* SEG_MAX */
    CHECK(w & (1ull << 5));      /* RO */
    CHECK(w & (1ull << 6));      /* BLK_SIZE */
    CHECK(w & (1ull << 9));      /* FLUSH */
    CHECK(w & (1ull << 11));     /* CONFIG_WCE (read only) */
    CHECK(!(w & (1ull << 0)));   /* legacy BARRIER */
    CHECK(!(w & (1ull << 7)));   /* legacy SCSI */
    CHECK(!(w & (1ull << 12)));  /* MQ: one queue in v1 */
    CHECK(!(w & (1ull << 17)));  /* ZONED */
}

static void test_config(void) {
    uint8_t c[VBLK_CFG_BYTES];
    struct vblk_geom g;
    uint64_t all = vblk_features_want() & ~(1ull << 5);   /* what QEMU offers a writable disk */

    /* QEMU's usual answer: 64 MiB, seg_max 254, blk_size 512, write-back. */
    cfg_make(c, 131072, 0, 254, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == 0);
    CHECK(g.sectors == 131072);
    CHECK(g.block_size == 512);
    CHECK(g.ro == 0 && g.flush == 1 && g.writeback == 1);
    CHECK(g.max_segs == VBLK_MAX_SEGS);
    CHECK(g.max_seg_bytes == 4096);          /* size_max 0 = no limit: a page */
    CHECK(g.max_sectors == VBLK_MAX_SEGS * 8);

    /* Without CONFIG_WCE the writeback byte means nothing; FLUSH without
     * CONFIG_WCE: assume a write-back cache (spec 5.2.5.1). */
    cfg_make(c, 8, 0, 254, 512, 0);
    CHECK(vblk_parse_config(c, sizeof c, all & ~(1ull << 11), 256, &g) == 0);
    CHECK(g.writeback == 1 && g.flush == 1);
    /* Neither FLUSH nor CONFIG_WCE: write-through, nothing to flush. */
    CHECK(vblk_parse_config(c, sizeof c, all & ~((1ull << 11) | (1ull << 9)), 256, &g) == 0);
    CHECK(g.writeback == 0 && g.flush == 0);
    /* CONFIG_WCE with writeback 0: write-through. */
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == 0);
    CHECK(g.writeback == 0 && g.flush == 1);

    /* RO */
    CHECK(vblk_parse_config(c, sizeof c, all | (1ull << 5), 256, &g) == 0);
    CHECK(g.ro == 1);
    CHECK(vblk_parse_config(c, sizeof c, all & ~(1ull << 5), 256, &g) == 0);
    CHECK(g.ro == 0);

    /* A 4 KiB logical block; requests must be whole blocks. */
    cfg_make(c, 1 << 20, 0, 254, 4096, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == 0);
    CHECK(g.block_size == 4096);
    /* ...but only when BLK_SIZE was negotiated. */
    CHECK(vblk_parse_config(c, sizeof c, all & ~(1ull << 6), 256, &g) == 0);
    CHECK(g.block_size == 512);
    /* blk_size not a power of two, under 512 or over a page (v1): refused. */
    for (uint32_t bad = 0; bad < 3; bad++) {
        static const uint32_t b[3] = { 1000, 256, 8192 };
        cfg_make(c, 1 << 20, 0, 254, b[bad], 1);
        CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);
    }
    /* Not a power of two even where the capacity is whole blocks of it. */
    cfg_make(c, 3 * 1024, 0, 254, 1536, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);
    /* Capacity 0, or not a whole number of blocks: refused. */
    cfg_make(c, 0, 0, 254, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);
    cfg_make(c, 9, 0, 254, 4096, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);
    /* A capacity whose byte size overflows 64 bits: refused. */
    cfg_make(c, 1ull << 56, 0, 254, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);
    cfg_make(c, (1ull << 54) - 8, 0, 254, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == 0);

    /* seg_max limits data segments; 0 with SEG_MAX is a broken device. */
    cfg_make(c, 1 << 20, 0, 3, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == 0);
    CHECK(g.max_segs == 3 && g.max_sectors == 3 * 8);
    cfg_make(c, 1 << 20, 0, 0, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);
    /* Without SEG_MAX the field is ignored. */
    CHECK(vblk_parse_config(c, sizeof c, all & ~(1ull << 2), 256, &g) == 0);
    CHECK(g.max_segs == VBLK_MAX_SEGS);
    /* A small queue: data segments + header + status must fit. */
    cfg_make(c, 1 << 20, 0, 254, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 4, &g) == 0);
    CHECK(g.max_segs == 2);
    CHECK(vblk_parse_config(c, sizeof c, all, 2, &g) == -1);
    /* size_max under a page: segments are that size, rounded down to a block. */
    cfg_make(c, 1 << 20, 1000, 254, 512, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == 0);
    CHECK(g.max_seg_bytes == 512 && g.max_sectors == VBLK_MAX_SEGS);
    cfg_make(c, 1 << 20, 1000, 254, 4096, 1);
    CHECK(vblk_parse_config(c, sizeof c, all, 256, &g) == -1);   /* can't carry one block */
    /* ...ignored without SIZE_MAX. */
    CHECK(vblk_parse_config(c, sizeof c, all & ~(1ull << 1), 256, &g) == 0);
    CHECK(g.max_seg_bytes == 4096);
    /* Too short a config read. */
    cfg_make(c, 8, 0, 254, 512, 1);
    CHECK(vblk_parse_config(c, 20, all, 256, &g) == -1);
}

static void test_header_status(void) {
    uint8_t h[VBLK_HDR_BYTES];
    memset(h, 0xee, sizeof h);
    vblk_header(h, VBLK_T_OUT, 0x0123456789abcdefull);
    CHECK(get32(h) == 1 && get32(h + 4) == 0 && get64(h + 8) == 0x0123456789abcdefull);
    vblk_header(h, VBLK_T_FLUSH, 77);    /* a flush always has sector 0 */
    CHECK(get32(h) == 4 && get64(h + 8) == 0);
    vblk_header(h, VBLK_T_IN, 5);
    CHECK(get32(h) == 0 && get64(h + 8) == 5);
    CHECK(VBLK_T_IN == 0 && VBLK_T_OUT == 1 && VBLK_T_FLUSH == 4 && VBLK_T_GET_ID == 8);

    CHECK(vblk_status(VBLK_S_OK) == 0);
    CHECK(vblk_status(VBLK_S_IOERR) == C2O_EIO);
    CHECK(vblk_status(VBLK_S_UNSUPP) == C2O_EIO);
    CHECK(vblk_status(VBLK_STATUS_UNSET) == C2O_EIO);   /* the device never wrote it */
    for (int s = 3; s < 256; s++) CHECK(vblk_status((uint8_t)s) == C2O_EIO);
}

/* Segments for a buffer: split at max_seg_bytes and at page ends. */
static void test_segments(void) {
    struct blkseg s[VBLK_MAX_SEGS];
    /* 16 KiB contiguous at a page boundary: 4 page segments. */
    CHECK(blk_segments(0x40000000, 16384, 4096, s, VBLK_MAX_SEGS) == 4);
    CHECK(s[0].phys == 0x40000000 && s[0].len == 4096 && s[3].phys == 0x40003000);
    /* Not page aligned: the first segment ends at the page. */
    CHECK(blk_segments(0x40000e00, 1024, 4096, s, VBLK_MAX_SEGS) == 2);
    CHECK(s[0].len == 512 && s[1].phys == 0x40001000 && s[1].len == 512);
    /* A small max: 512-byte pieces. */
    CHECK(blk_segments(0x40000000, 2048, 512, s, VBLK_MAX_SEGS) == 4);
    /* More pieces than room: -1. */
    CHECK(blk_segments(0x40000000, 4096 * 17, 4096, s, VBLK_MAX_SEGS) == -1);
    CHECK(blk_segments(0x40000000, 0, 4096, s, VBLK_MAX_SEGS) == -1);
}

/* What a raw read or write may touch: aligned to the block size, clamped
 * at the end of the device, refused on a read-only one. */
static void test_rules(void) {
    struct blkdev d;
    memset(&d, 0, sizeof d);
    d.sectors = 2048;          /* 1 MiB */
    d.block_size = 512;
    uint64_t n;
    CHECK(blk_clamp(&d, 0, 0, 4096, &n) == 0 && n == 4096);
    CHECK(blk_clamp(&d, 1, 512, 1024, &n) == 0 && n == 1024);
    CHECK(blk_clamp(&d, 0, 1, 512, &n) == C2O_EINVAL);         /* offset */
    CHECK(blk_clamp(&d, 0, 512, 100, &n) == C2O_EINVAL);       /* length */
    CHECK(blk_clamp(&d, 0, (1 << 20) - 512, 4096, &n) == 0 && n == 512);   /* clamped */
    CHECK(blk_clamp(&d, 0, 1 << 20, 512, &n) == 0 && n == 0);  /* at the end: EOF */
    CHECK(blk_clamp(&d, 0, (1 << 20) + 512, 512, &n) == 0 && n == 0);
    CHECK(blk_clamp(&d, 1, 1 << 20, 512, &n) == C2O_ENOSPC);   /* writing past the end */
    CHECK(blk_clamp(&d, 1, (1 << 20) - 512, 1024, &n) == 0 && n == 512);
    CHECK(blk_clamp(&d, 0, 0, 0, &n) == 0 && n == 0);
    CHECK(blk_clamp(&d, 0, UINT64_MAX - 511, 512, &n) == 0 && n == 0);   /* no overflow */
    CHECK(blk_clamp(&d, 0, 512, UINT64_MAX - 511, &n) == 0 && n == (1 << 20) - 512);
    d.ro = 1;
    CHECK(blk_clamp(&d, 1, 0, 512, &n) == C2O_EROFS);
    CHECK(blk_clamp(&d, 0, 0, 512, &n) == 0 && n == 512);
    d.ro = 0;
    d.block_size = 4096;
    d.sectors = 64;
    CHECK(blk_clamp(&d, 0, 512, 4096, &n) == C2O_EINVAL);
    CHECK(blk_clamp(&d, 0, 4096, 8192, &n) == 0 && n == 8192);
    CHECK(blk_clamp(&d, 0, 4096, 512, &n) == C2O_EINVAL);

    /* Random ranges against a model. */
    uint64_t r = 12345;
    for (int i = 0; i < 200000; i++) {
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        d.block_size = 512u << (r % 4);
        d.sectors = ((r >> 3) % 64 + 1) * (d.block_size / 512);
        d.ro = (r >> 10) & 1;
        int w = (r >> 11) & 1;
        uint64_t size = d.sectors * 512;
        uint64_t off = (r >> 12) % (size + 3 * d.block_size), len = (r >> 30) % (size + 2 * d.block_size);
        if ((r >> 50) & 1) { off -= off % d.block_size; len -= len % d.block_size; }
        int want;
        uint64_t wn = 0;
        if (off % d.block_size || len % d.block_size) want = C2O_EINVAL;
        else if (w && d.ro) want = C2O_EROFS;
        else if (off >= size) { want = (w && len) ? C2O_ENOSPC : 0; }
        else { want = 0; wn = len < size - off ? len : size - off; }
        int got = blk_clamp(&d, w, off, len, &n);
        CHECK(got == want);
        if (got == 0 && want == 0) CHECK(n == wn);
    }
}

static void test_devctl(void) {
    struct blkdev d;
    memset(&d, 0, sizeof d);
    d.sectors = 2048;
    d.block_size = 4096;
    d.max_sectors = 128;
    d.writeback = 1;
    d.index = 3;
    struct c2o_blk_info info;
    size_t out = 99;
    memset(&info, 0xee, sizeof info);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_INFO, sizeof info, &info, &out) == 0);
    CHECK(out == sizeof info);
    CHECK(info.bytes == 1 << 20 && info.block_size == 4096 && info.max_io == 65536);
    CHECK(info.flags == C2O_BLK_WRITEBACK && info.index == 3);
    CHECK_STR(info.name, "virtio-blk");
    CHECK(info.part == 0 && info.start == 0);              /* a whole disk */
    for (int k = 0; k < 16; k++) CHECK(info.type[k] == 0);
    /* D2: a partition says which slot, where it starts on its disk, its type. */
    struct blkdev whole = d;
    d.parent = &whole;
    d.part = 4;
    d.start = 36864;
    for (int k = 0; k < 16; k++) d.type[k] = (uint8_t)(0xa0 + k);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_INFO, sizeof info, &info, &out) == 0);
    CHECK(info.part == 4 && info.start == 36864 && info.type[0] == 0xa0 && info.type[15] == 0xaf);
    d.parent = 0;
    d.part = 0;
    d.start = 0;
    d.ro = 1;
    d.writeback = 0;
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_INFO, sizeof info, &info, &out) == 0 && info.flags == C2O_BLK_RDONLY);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_INFO, sizeof info - 1, &info, &out) == C2O_EINVAL && out == 0);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_INFO, sizeof info + 1, &info, &out) == C2O_EINVAL);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_FLUSH, 0, &info, &out) == 0 && out == 0);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_BLK_FLUSH, 4, &info, &out) == C2O_EINVAL);
    CHECK(blk_devctl_check(&d, C2O_DEVCTL_DISPLAY_INFO, 0, &info, &out) == C2O_ENOSYS);
    CHECK(blk_devctl_check(&d, 0x0303, 0, &info, &out) == C2O_ENOSYS);
}

/* How many sectors one request from phys may carry: the segments it
 * needs (split at segment-size boundaries) must fit max_segs. */
static void test_chunk(void) {
    struct blkdev d;
    memset(&d, 0, sizeof d);
    d.sectors = 1 << 20;
    d.block_size = 512;
    d.max_segs = 16;
    d.max_seg_bytes = 4096;
    d.max_sectors = 128;
    CHECK(blk_chunk(&d, 0x40000000, 1000) == 128);
    CHECK(blk_chunk(&d, 0x40000000, 5) == 5);
    CHECK(blk_chunk(&d, 0x40000e00, 1000) == 121);    /* 512 + 15 pages */
    CHECK(blk_chunk(&d, 0x40000e00, 127) == 121);
    CHECK(blk_chunk(&d, 0x40000200, 1000) == 127);    /* 3584 + 15 pages */
    d.block_size = 4096;
    CHECK(blk_chunk(&d, 0x40000200, 1000) == 120);    /* rounded down to whole blocks */
    d.block_size = 512;
    d.max_segs = 1;
    d.max_sectors = 8;
    CHECK(blk_chunk(&d, 0x40000e00, 100) == 1);
    d.block_size = 4096;
    CHECK(blk_chunk(&d, 0x40000e00, 100) == 0);       /* can't carry one block from there */
    CHECK(blk_chunk(&d, 0x40000000, 0) == 0);
    /* Random: what blk_chunk says always splits into at most max_segs. */
    uint64_t r = 99;
    for (int i = 0; i < 100000; i++) {
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        d.block_size = 512u << (r % 4);
        d.max_seg_bytes = 512u << ((r >> 2) % 4);
        if (d.max_seg_bytes < d.block_size) d.max_seg_bytes = d.block_size;
        d.max_segs = 1 + (r >> 4) % 16;
        d.max_sectors = d.max_segs * d.max_seg_bytes / 512;
        uint64_t phys = 0x40000000 + ((r >> 8) % 8192) * 512, want = 1 + (r >> 24) % 300;
        uint64_t k = blk_chunk(&d, phys, want);
        CHECK(k <= want && k <= d.max_sectors && k % (d.block_size / 512) == 0);
        struct blkseg sg[16];
        if (k) CHECK(blk_segments(phys, k * 512, d.max_seg_bytes, sg, (int)d.max_segs) > 0);
        /* and one more block would not fit (unless capped by want or max) */
        uint64_t k2 = k + d.block_size / 512;
        if (k2 <= want && k2 <= d.max_sectors)
            CHECK(blk_segments(phys, k2 * 512, d.max_seg_bytes, sg, (int)d.max_segs) == -1);
    }
}

int main(void) {
    test_chunk();
    test_devctl();
    test_features();
    test_config();
    test_header_status();
    test_segments();
    test_rules();
    CHECK_DONE("test_vblk");
}
