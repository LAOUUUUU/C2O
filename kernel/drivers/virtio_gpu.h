/* virtio-gpu 2D (G2), from the virtio specification's section 5.7 "GPU
 * Device" (virtio-spec sources, read in full 2026-12-01): device id 16,
 * controlq 0 and cursorq 1, struct virtio_gpu_ctrl_hdr, the 2D and cursor
 * commands, responses and VIRTIO_GPU_EVENT_DISPLAY. There is no vblank
 * event in the command set: the guest paces itself, and a finished
 * RESOURCE_FLUSH means "handed over", not "on the glass". Builders and
 * parsers here are pure (virtio_gpu_proto.cpp, host-tested and fuzzed).
 * Our own code. */
#ifndef C2O_DRIVERS_VIRTIO_GPU_H
#define C2O_DRIVERS_VIRTIO_GPU_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
    GPU_CMD_GET_DISPLAY_INFO = 0x0100,
    GPU_CMD_RESOURCE_CREATE_2D = 0x0101,
    GPU_CMD_RESOURCE_UNREF = 0x0102,
    GPU_CMD_SET_SCANOUT = 0x0103,
    GPU_CMD_RESOURCE_FLUSH = 0x0104,
    GPU_CMD_TRANSFER_TO_HOST_2D = 0x0105,
    GPU_CMD_RESOURCE_ATTACH_BACKING = 0x0106,
    GPU_CMD_RESOURCE_DETACH_BACKING = 0x0107,
    GPU_CMD_UPDATE_CURSOR = 0x0300,
    GPU_CMD_MOVE_CURSOR = 0x0301,
    GPU_RESP_OK_NODATA = 0x1100,
    GPU_RESP_OK_DISPLAY_INFO = 0x1101,
    GPU_RESP_ERR_UNSPEC = 0x1200,
    GPU_RESP_ERR_OUT_OF_MEMORY = 0x1201,
    GPU_RESP_ERR_INVALID_SCANOUT_ID = 0x1202,
    GPU_RESP_ERR_INVALID_RESOURCE_ID = 0x1203,
    GPU_RESP_ERR_INVALID_CONTEXT_ID = 0x1204,
    GPU_RESP_ERR_INVALID_PARAMETER = 0x1205,
};
#define GPU_FLAG_FENCE 1u
#define GPU_EVENT_DISPLAY 1u
#define GPU_FORMAT_B8G8R8A8 1u        /* 0xAARRGGBB words, little-endian */
#define GPU_FORMAT_B8G8R8X8 2u        /* 0x00RRGGBB words: our frame */
#define GPU_MAX_SCANOUTS 16
#define GPU_HDR 24
#define GPU_DISPLAY_INFO_BYTES (GPU_HDR + GPU_MAX_SCANOUTS * 24)
#define GPU_CURSOR_SIDE 64
/* Config space: events_read, events_clear, num_scanouts, num_capsets. */
#define GPU_CFG_EVENTS_READ 0
#define GPU_CFG_EVENTS_CLEAR 4
#define GPU_CFG_NUM_SCANOUTS 8

struct gpu_rect { uint32_t x, y, w, h; };
struct gpu_mode {
    struct gpu_rect r;
    int enabled;
};

/* Builders: the request in out (at least the returned length; 512 bytes is
 * always enough), little-endian. They return the length. */
size_t gpu_req_hdr(uint8_t *out, uint32_t type, uint32_t flags, uint64_t fence);
size_t gpu_req_create_2d(uint8_t *out, uint32_t id, uint32_t format, uint32_t w, uint32_t h);
size_t gpu_req_unref(uint8_t *out, uint32_t id);
size_t gpu_req_set_scanout(uint8_t *out, uint32_t scanout, uint32_t id, struct gpu_rect r);
size_t gpu_req_flush(uint8_t *out, uint32_t id, struct gpu_rect r);
size_t gpu_req_transfer(uint8_t *out, uint32_t id, struct gpu_rect r, uint64_t offset, uint32_t flags,
                        uint64_t fence);
/* One backing entry per (addr, len) pair; at most 16. 0 if too many. */
size_t gpu_req_attach(uint8_t *out, uint32_t id, const uint64_t *addr, const uint32_t *len, unsigned n);
size_t gpu_req_detach(uint8_t *out, uint32_t id);
size_t gpu_req_cursor(uint8_t *out, uint32_t type, uint32_t scanout, uint32_t x, uint32_t y, uint32_t id,
                      uint32_t hx, uint32_t hy);

/* Parsers. A response of len bytes (as the device reported writing):
 * 0 if it is the expected type (and, for a fenced request, carries the
 * fence back), else the response type, or -1 if it is too short. */
long gpu_resp_check(const uint8_t *resp, size_t len, uint32_t want, uint32_t flags, uint64_t fence);
/* GET_DISPLAY_INFO's answer: up to 16 modes, a mode with a side of 0 or
 * outside 16..4096 marked disabled. Returns the number of enabled modes,
 * or -1 if the response is short or the wrong type. */
int gpu_parse_display_info(const uint8_t *resp, size_t len, struct gpu_mode out[GPU_MAX_SCANOUTS]);
const char *gpu_resp_name(long type);

#ifdef __cplusplus
}
#endif
#endif
