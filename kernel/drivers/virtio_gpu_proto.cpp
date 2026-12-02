// virtio-gpu 2D requests and responses (G2): layouts from the virtio
// specification's section 5.7 (struct virtio_gpu_ctrl_hdr and the command
// structs), little-endian, written byte by byte (no alignment or struct
// padding assumptions). Pure; built into the kernel and into
// tests/host/test_virtio_gpu.c. Our own code.
#include "virtio_gpu.h"
#include "display.h"

namespace {

void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
void put64(uint8_t *p, uint64_t v) {
    put32(p, static_cast<uint32_t>(v));
    put32(p + 4, static_cast<uint32_t>(v >> 32));
}
uint32_t get32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}
uint64_t get64(const uint8_t *p) { return get32(p) | static_cast<uint64_t>(get32(p + 4)) << 32; }

void put_rect(uint8_t *p, gpu_rect r) {
    put32(p, r.x);
    put32(p + 4, r.y);
    put32(p + 8, r.w);
    put32(p + 12, r.h);
}

}  // namespace

extern "C" size_t gpu_req_hdr(uint8_t *out, uint32_t type, uint32_t flags, uint64_t fence) {
    put32(out, type);
    put32(out + 4, flags);
    put64(out + 8, fence);
    put32(out + 16, 0);      // ctx_id
    put32(out + 20, 0);      // ring_idx and padding
    return GPU_HDR;
}

extern "C" size_t gpu_req_create_2d(uint8_t *out, uint32_t id, uint32_t format, uint32_t w, uint32_t h) {
    gpu_req_hdr(out, GPU_CMD_RESOURCE_CREATE_2D, 0, 0);
    put32(out + 24, id);
    put32(out + 28, format);
    put32(out + 32, w);
    put32(out + 36, h);
    return 40;
}

extern "C" size_t gpu_req_unref(uint8_t *out, uint32_t id) {
    gpu_req_hdr(out, GPU_CMD_RESOURCE_UNREF, 0, 0);
    put32(out + 24, id);
    put32(out + 28, 0);
    return 32;
}

extern "C" size_t gpu_req_set_scanout(uint8_t *out, uint32_t scanout, uint32_t id, struct gpu_rect r) {
    gpu_req_hdr(out, GPU_CMD_SET_SCANOUT, 0, 0);
    put_rect(out + 24, r);
    put32(out + 40, scanout);
    put32(out + 44, id);
    return 48;
}

extern "C" size_t gpu_req_flush(uint8_t *out, uint32_t id, struct gpu_rect r) {
    gpu_req_hdr(out, GPU_CMD_RESOURCE_FLUSH, 0, 0);
    put_rect(out + 24, r);
    put32(out + 40, id);
    put32(out + 44, 0);
    return 48;
}

extern "C" size_t gpu_req_transfer(uint8_t *out, uint32_t id, struct gpu_rect r, uint64_t offset, uint32_t flags,
                                   uint64_t fence) {
    gpu_req_hdr(out, GPU_CMD_TRANSFER_TO_HOST_2D, flags, fence);
    put_rect(out + 24, r);
    put64(out + 40, offset);
    put32(out + 48, id);
    put32(out + 52, 0);
    return 56;
}

extern "C" size_t gpu_req_attach(uint8_t *out, uint32_t id, const uint64_t *addr, const uint32_t *len, unsigned n) {
    if (!n || n > 16) return 0;
    gpu_req_hdr(out, GPU_CMD_RESOURCE_ATTACH_BACKING, 0, 0);
    put32(out + 24, id);
    put32(out + 28, n);
    for (unsigned i = 0; i < n; i++) {
        put64(out + 32 + 16 * i, addr[i]);
        put32(out + 40 + 16 * i, len[i]);
        put32(out + 44 + 16 * i, 0);
    }
    return 32 + 16 * n;
}

extern "C" size_t gpu_req_detach(uint8_t *out, uint32_t id) {
    gpu_req_hdr(out, GPU_CMD_RESOURCE_DETACH_BACKING, 0, 0);
    put32(out + 24, id);
    put32(out + 28, 0);
    return 32;
}

extern "C" size_t gpu_req_cursor(uint8_t *out, uint32_t type, uint32_t scanout, uint32_t x, uint32_t y, uint32_t id,
                                 uint32_t hx, uint32_t hy) {
    gpu_req_hdr(out, type, 0, 0);
    put32(out + 24, scanout);
    put32(out + 28, x);
    put32(out + 32, y);
    put32(out + 36, 0);
    put32(out + 40, id);
    put32(out + 44, hx);
    put32(out + 48, hy);
    put32(out + 52, 0);
    return 56;
}

extern "C" long gpu_resp_check(const uint8_t *resp, size_t len, uint32_t want, uint32_t flags, uint64_t fence) {
    if (!resp || len < GPU_HDR) return -1;
    uint32_t type = get32(resp);
    if (type != want) return type ? static_cast<long>(type) : -1;
    if (flags & GPU_FLAG_FENCE) {
        if (!(get32(resp + 4) & GPU_FLAG_FENCE) || get64(resp + 8) != fence) return -1;
    }
    return 0;
}

extern "C" int gpu_parse_display_info(const uint8_t *resp, size_t len, struct gpu_mode out[GPU_MAX_SCANOUTS]) {
    if (!resp || len < GPU_DISPLAY_INFO_BYTES || get32(resp) != GPU_RESP_OK_DISPLAY_INFO) return -1;
    int enabled = 0;
    for (int i = 0; i < GPU_MAX_SCANOUTS; i++) {
        const uint8_t *p = resp + GPU_HDR + 24 * i;
        gpu_mode &m = out[i];
        m.r = { get32(p), get32(p + 4), get32(p + 8), get32(p + 12) };
        m.enabled = get32(p + 16) != 0 && m.r.w >= DISPLAY_MIN_SIDE && m.r.w <= DISPLAY_MAX_SIDE &&
                    m.r.h >= DISPLAY_MIN_SIDE && m.r.h <= DISPLAY_MAX_SIDE;
        enabled += m.enabled;
    }
    return enabled;
}

extern "C" const char *gpu_resp_name(long type) {
    switch (type) {
    case -1: return "short or malformed";
    case GPU_RESP_OK_NODATA: return "ok";
    case GPU_RESP_OK_DISPLAY_INFO: return "display info";
    case GPU_RESP_ERR_UNSPEC: return "unspecified error";
    case GPU_RESP_ERR_OUT_OF_MEMORY: return "out of memory";
    case GPU_RESP_ERR_INVALID_SCANOUT_ID: return "invalid scanout";
    case GPU_RESP_ERR_INVALID_RESOURCE_ID: return "invalid resource";
    case GPU_RESP_ERR_INVALID_CONTEXT_ID: return "invalid context";
    case GPU_RESP_ERR_INVALID_PARAMETER: return "invalid parameter";
    default: return "unknown";
    }
}
