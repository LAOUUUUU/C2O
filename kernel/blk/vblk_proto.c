/* The virtio-blk protocol, pure (disk lane D1, decision 027): features,
 * the configuration space, request headers and status bytes. Written from
 * the OASIS VIRTIO 1.3 specification (Committee Specification Draft 01,
 * 2023-10-06), section 5.2 "Block Device": 5.2.3 feature bits, 5.2.4 the
 * configuration layout (capacity in 512-byte sectors, size_max, seg_max,
 * blk_size, writeback at byte 32), 5.2.5 the write-cache rules, 5.2.6 the
 * request layout. Host-tested by tests/host/test_vblk.c. Our own code. */
#include "blk.h"
#include "c2o_abi.h"

uint64_t vblk_features_want(void) {
    return VBLK_F_SIZE_MAX | VBLK_F_SEG_MAX | VBLK_F_RO | VBLK_F_BLK_SIZE | VBLK_F_FLUSH | VBLK_F_CONFIG_WCE;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int vblk_parse_config(const uint8_t *cfg, size_t n, uint64_t features, unsigned queue_size, struct vblk_geom *g) {
    if (!cfg || !g || n < VBLK_CFG_BYTES) return -1;
    uint64_t sectors = le32(cfg) | (uint64_t)le32(cfg + 4) << 32;
    uint32_t size_max = le32(cfg + 8), seg_max = le32(cfg + 12), blk = le32(cfg + 20);
    uint8_t wb = cfg[32];

    uint32_t bs = 512;
    if (features & VBLK_F_BLK_SIZE) {
        if (blk < 512 || blk > 4096 || (blk & (blk - 1))) return -1;   /* larger blocks: later */
        bs = blk;
    }
    /* Byte size must fit 64 bits; the device a whole number of blocks. */
    if (!sectors || sectors > (UINT64_MAX >> 9) || (sectors * 512) % bs) return -1;

    /* Data segments: our cap, the device's seg_max, and what the queue
     * holds next to the header and status descriptors. */
    uint32_t segs = VBLK_MAX_SEGS;
    if (features & VBLK_F_SEG_MAX) {
        if (!seg_max) return -1;
        if (seg_max < segs) segs = seg_max;
    }
    if (queue_size < 3) return -1;
    if (queue_size - 2 < segs) segs = queue_size - 2;

    /* Bytes per segment: a page, or the device's size_max rounded down to
     * 512. One block never spans two segments, so a segment holds at
     * least a block. */
    uint32_t segb = 4096;
    if ((features & VBLK_F_SIZE_MAX) && size_max && size_max < segb) segb = size_max & ~511u;
    if (segb < bs) return -1;

    g->sectors = sectors;
    g->block_size = bs;
    g->max_segs = segs;
    g->max_seg_bytes = segb;
    g->max_sectors = segs * segb / 512;
    g->ro = (features & VBLK_F_RO) != 0;
    g->flush = (features & VBLK_F_FLUSH) != 0;
    /* 5.2.5.1: CONFIG_WCE → the writeback byte says; FLUSH alone → assume
     * a write-back cache; neither → write-through. */
    if (features & VBLK_F_CONFIG_WCE) g->writeback = wb != 0;
    else g->writeback = g->flush;
    return 0;
}

void vblk_header(uint8_t out[VBLK_HDR_BYTES], uint32_t type, uint64_t sector) {
    if (type == VBLK_T_FLUSH) sector = 0;     /* 5.2.6.1: sector 0 for a flush */
    for (int i = 0; i < 4; i++) out[i] = (uint8_t)(type >> (8 * i));
    for (int i = 4; i < 8; i++) out[i] = 0;
    for (int i = 0; i < 8; i++) out[8 + i] = (uint8_t)(sector >> (8 * i));
}

int vblk_status(uint8_t status) { return status == VBLK_S_OK ? 0 : C2O_EIO; }
