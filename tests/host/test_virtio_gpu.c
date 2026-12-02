/* Host tests for kernel/drivers/virtio_gpu_proto.cpp (G2): every request's
 * bytes against the layouts in the virtio spec's section 5.7, response
 * checks (types, fences, short answers), the display-info parser on good,
 * odd and short answers, and 300,000 random and mutated responses under
 * ASan/UBSan (never a read past len, never a mode outside the limits).
 * Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "../../kernel/drivers/virtio_gpu.h"

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static void test_requests(void) {
    uint8_t b[512];
    memset(b, 0xAA, sizeof b);
    CHECK(gpu_req_hdr(b, GPU_CMD_GET_DISPLAY_INFO, 0, 0) == 24);
    CHECK(le32(b) == 0x100 && le32(b + 4) == 0 && le64(b + 8) == 0 && le32(b + 16) == 0);
    CHECK(b[20] == 0 && b[21] == 0 && b[22] == 0 && b[23] == 0);   /* ring_idx, padding */

    CHECK(gpu_req_create_2d(b, 7, GPU_FORMAT_B8G8R8X8, 1280, 800) == 40);
    CHECK(le32(b) == 0x101 && le32(b + 24) == 7 && le32(b + 28) == 2 && le32(b + 32) == 1280 && le32(b + 36) == 800);

    CHECK(gpu_req_unref(b, 9) == 32 && le32(b) == 0x102 && le32(b + 24) == 9 && le32(b + 28) == 0);

    struct gpu_rect r = { 1, 2, 3, 4 };
    CHECK(gpu_req_set_scanout(b, 0, 5, r) == 48);
    CHECK(le32(b) == 0x103 && le32(b + 24) == 1 && le32(b + 28) == 2 && le32(b + 32) == 3 && le32(b + 36) == 4);
    CHECK(le32(b + 40) == 0 && le32(b + 44) == 5);

    CHECK(gpu_req_flush(b, 5, r) == 48 && le32(b) == 0x104 && le32(b + 24) == 1 && le32(b + 40) == 5 &&
          le32(b + 44) == 0);

    CHECK(gpu_req_transfer(b, 5, r, 0x123456789ull, GPU_FLAG_FENCE, 77) == 56);
    CHECK(le32(b) == 0x105 && le32(b + 4) == 1 && le64(b + 8) == 77);
    CHECK(le32(b + 24) == 1 && le32(b + 36) == 4 && le64(b + 40) == 0x123456789ull && le32(b + 48) == 5 &&
          le32(b + 52) == 0);

    uint64_t addr[3] = { 0x40000000, 0x40400000, 0x48000000 };
    uint32_t len[3] = { 4u << 20, 4u << 20, 4096 };
    CHECK(gpu_req_attach(b, 5, addr, len, 3) == 32 + 3 * 16);
    CHECK(le32(b) == 0x106 && le32(b + 24) == 5 && le32(b + 28) == 3);
    CHECK(le64(b + 32) == 0x40000000 && le32(b + 40) == (4u << 20) && le32(b + 44) == 0);
    CHECK(le64(b + 64) == 0x48000000 && le32(b + 72) == 4096);
    uint64_t many[17] = { 0 };
    uint32_t mlen[17] = { 0 };
    CHECK(gpu_req_attach(b, 5, many, mlen, 17) == 0);
    CHECK(gpu_req_attach(b, 5, addr, len, 0) == 0);

    CHECK(gpu_req_detach(b, 5) == 32 && le32(b) == 0x107 && le32(b + 24) == 5);

    CHECK(gpu_req_cursor(b, GPU_CMD_UPDATE_CURSOR, 0, 100, 200, 9, 3, 4) == 56);
    CHECK(le32(b) == 0x300 && le32(b + 24) == 0 && le32(b + 28) == 100 && le32(b + 32) == 200 &&
          le32(b + 36) == 0 && le32(b + 40) == 9 && le32(b + 44) == 3 && le32(b + 48) == 4 && le32(b + 52) == 0);
}

static void test_responses(void) {
    uint8_t b[GPU_DISPLAY_INFO_BYTES];
    memset(b, 0, sizeof b);
    gpu_req_hdr(b, GPU_RESP_OK_NODATA, 0, 0);
    CHECK(gpu_resp_check(b, 24, GPU_RESP_OK_NODATA, 0, 0) == 0);
    CHECK(gpu_resp_check(b, 23, GPU_RESP_OK_NODATA, 0, 0) == -1);
    CHECK(gpu_resp_check(b, 24, GPU_RESP_OK_DISPLAY_INFO, 0, 0) == GPU_RESP_OK_NODATA);
    gpu_req_hdr(b, GPU_RESP_ERR_INVALID_PARAMETER, 0, 0);
    CHECK(gpu_resp_check(b, 24, GPU_RESP_OK_NODATA, 0, 0) == GPU_RESP_ERR_INVALID_PARAMETER);
    CHECK(!strcmp(gpu_resp_name(GPU_RESP_ERR_INVALID_PARAMETER), "invalid parameter"));
    CHECK(!strcmp(gpu_resp_name(0x9999), "unknown"));
    /* Fences: the flag and the id must come back. */
    gpu_req_hdr(b, GPU_RESP_OK_NODATA, GPU_FLAG_FENCE, 42);
    CHECK(gpu_resp_check(b, 24, GPU_RESP_OK_NODATA, GPU_FLAG_FENCE, 42) == 0);
    CHECK(gpu_resp_check(b, 24, GPU_RESP_OK_NODATA, GPU_FLAG_FENCE, 43) != 0);
    gpu_req_hdr(b, GPU_RESP_OK_NODATA, 0, 42);
    CHECK(gpu_resp_check(b, 24, GPU_RESP_OK_NODATA, GPU_FLAG_FENCE, 42) != 0);

    struct gpu_mode m[GPU_MAX_SCANOUTS];
    memset(b, 0, sizeof b);
    gpu_req_hdr(b, GPU_RESP_OK_DISPLAY_INFO, 0, 0);
    put32(b + 24 + 8, 1280);
    put32(b + 24 + 12, 800);
    put32(b + 24 + 16, 1);
    put32(b + 48 + 0, 1280);       /* scanout 1 to the right, enabled */
    put32(b + 48 + 8, 640);
    put32(b + 48 + 12, 480);
    put32(b + 48 + 16, 1);
    put32(b + 72 + 8, 5000);       /* scanout 2: too wide */
    put32(b + 72 + 12, 400);
    put32(b + 72 + 16, 1);
    put32(b + 96 + 8, 0);          /* scanout 3: enabled, zero size */
    put32(b + 96 + 16, 1);
    put32(b + 120 + 8, 800);       /* scanout 4: a size but not enabled */
    put32(b + 120 + 12, 600);
    CHECK(gpu_parse_display_info(b, sizeof b, m) == 2);
    CHECK(m[0].enabled && m[0].r.w == 1280 && m[0].r.h == 800 && m[0].r.x == 0);
    CHECK(m[1].enabled && m[1].r.x == 1280 && m[1].r.w == 640);
    CHECK(!m[2].enabled && !m[3].enabled && !m[4].enabled && !m[15].enabled);
    CHECK(gpu_parse_display_info(b, sizeof b - 1, m) == -1);
    put32(b, GPU_RESP_OK_NODATA);
    CHECK(gpu_parse_display_info(b, sizeof b, m) == -1);
    put32(b, GPU_RESP_OK_DISPLAY_INFO);
    put32(b + 24 + 8, 15);
    CHECK(gpu_parse_display_info(b, sizeof b, m) == 1 && !m[0].enabled);
    put32(b + 24 + 8, 4096);
    put32(b + 24 + 12, 4096);
    CHECK(gpu_parse_display_info(b, sizeof b, m) == 2 && m[0].enabled);
    put32(b + 24 + 0, 0xfffffff0u);   /* a position that would wrap */
    CHECK(gpu_parse_display_info(b, sizeof b, m) == 2 && m[0].enabled && m[0].r.x == 0xfffffff0u);
}

static void test_fuzz(void) {
    srand(3);
    for (int round = 0; round < 300000; round++) {
        size_t n = (size_t)(rand() % (GPU_DISPLAY_INFO_BYTES + 8)) + 1;
        uint8_t *b = malloc(n);
        for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand();
        if (n >= 4 && rand() % 2) put32(b, GPU_RESP_OK_DISPLAY_INFO);
        struct gpu_mode m[GPU_MAX_SCANOUTS];
        int e = gpu_parse_display_info(b, n, m);
        CHECK(e >= -1 && e <= GPU_MAX_SCANOUTS);
        if (e >= 0) {
            int count = 0;
            for (int i = 0; i < GPU_MAX_SCANOUTS; i++)
                if (m[i].enabled) {
                    count++;
                    CHECK(m[i].r.w >= 16 && m[i].r.w <= 4096 && m[i].r.h >= 16 && m[i].r.h <= 4096);
                }
            CHECK(count == e);
        }
        (void)gpu_resp_check(b, n, GPU_RESP_OK_NODATA, (uint32_t)rand() % 2, (uint64_t)rand());
        free(b);
    }
}

int main(void) {
    test_requests();
    test_responses();
    test_fuzz();
    CHECK_DONE("test_virtio_gpu");
}
