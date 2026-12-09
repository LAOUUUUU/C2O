/* Block devices and the virtio-blk protocol (disk lane D1, decision 027,
 * docs/modules/disk.md). The protocol facts come from the OASIS VIRTIO 1.3
 * specification, section 5.2 "Block Device". Our own code.
 *
 * Pure parts (host-tested): vblk_proto.c (features, config, headers,
 * status) and blk_core.c (segments, the rules for raw reads and writes).
 * Kernel parts: blkdev.c (the device list, synchronous I/O, /dev/vdN
 * files) and drivers/virtio_blk.cpp. */
#ifndef C2O_BLK_H
#define C2O_BLK_H
#include <stddef.h>
#include <stdint.h>
struct vnode;
#ifdef __cplusplus
extern "C" {
#endif

/* ---- virtio-blk protocol (vblk_proto.c) ---- */
#define VIRTIO_ID_BLOCK 2
#define VBLK_F_SIZE_MAX   (1ull << 1)
#define VBLK_F_SEG_MAX    (1ull << 2)
#define VBLK_F_RO         (1ull << 5)
#define VBLK_F_BLK_SIZE   (1ull << 6)
#define VBLK_F_FLUSH      (1ull << 9)
#define VBLK_F_CONFIG_WCE (1ull << 11)

#define VBLK_T_IN     0
#define VBLK_T_OUT    1
#define VBLK_T_FLUSH  4
#define VBLK_T_GET_ID 8
#define VBLK_S_OK     0
#define VBLK_S_IOERR  1
#define VBLK_S_UNSUPP 2
#define VBLK_STATUS_UNSET 0xff    /* what the driver puts in the status byte before sending */

#define VBLK_HDR_BYTES 16         /* le32 type, le32 reserved, le64 sector */
#define VBLK_CFG_BYTES 34         /* capacity .. writeback: what the driver reads */
#define VBLK_MAX_SEGS  16         /* data segments per request we ever send */

struct vblk_geom {
    uint64_t sectors;             /* capacity in 512-byte sectors */
    uint32_t block_size;          /* logical block: requests are whole blocks */
    uint32_t max_segs;            /* data segments per request */
    uint32_t max_seg_bytes;       /* bytes per segment (a page, or less) */
    uint32_t max_sectors;         /* per request: max_segs * max_seg_bytes / 512 */
    int ro;                       /* VBLK_F_RO */
    int flush;                    /* VBLK_F_FLUSH negotiated: FLUSH requests work */
    int writeback;                /* completed writes need a FLUSH to be durable */
};

/* The features the driver asks for. */
uint64_t vblk_features_want(void);
/* cfg: n bytes of configuration space from offset 0; features: what was
 * negotiated; queue_size: entries in the request queue. 0, or -1 for a
 * configuration we refuse (no capacity, a bad block size, limits that
 * can't carry one block). */
int vblk_parse_config(const uint8_t *cfg, size_t n, uint64_t features, unsigned queue_size, struct vblk_geom *g);
/* The 16-byte request header (FLUSH always with sector 0). */
void vblk_header(uint8_t out[VBLK_HDR_BYTES], uint32_t type, uint64_t sector);
/* A finished request's status byte: 0 or C2O_EIO. */
int vblk_status(uint8_t status);

/* ---- block devices (blk_core.c, blkdev.c) ---- */
struct blkseg {
    uint64_t phys;
    uint32_t len;
};

#define BLK_READ  0
#define BLK_WRITE 1
#define BLK_FLUSH 2

struct blkdev {
    char name[16];                /* "vd0" */
    uint64_t sectors;             /* 512-byte sectors */
    uint32_t block_size;
    uint32_t max_sectors;         /* per submit */
    uint32_t max_seg_bytes;
    uint32_t max_segs;            /* data segments per submit */
    int ro, writeback;
    uint32_t index;               /* among block devices, in the order found */
    volatile uint64_t flushes;    /* FLUSH requests sent (tests) */
    /* D2: a GPT partition of parent: sectors start.. of it, slot part
     * (1-based), its type GUID. parent 0 for a whole disk. */
    struct blkdev *parent;
    uint64_t start;
    uint32_t part;
    uint8_t type[16];
    /* One request, synchronous: op BLK_READ/WRITE (nseg segments, whole
     * blocks, inside the device) or BLK_FLUSH (none). 0 or a negative error. */
    int (*submit)(struct blkdev *d, int op, uint64_t sector, const struct blkseg *s, int nseg);
    void *priv;
};

/* Split a physically contiguous buffer into segments of at most max bytes
 * that never cross a page: how many, or -1 (len 0, or more than cap). */
int blk_segments(uint64_t phys, uint64_t len, uint32_t max, struct blkseg *s, int cap);
/* Sectors one request may carry from phys (at most want): whole blocks
 * whose segments (split at max_seg_bytes boundaries) fit max_segs, and at
 * most max_sectors. 0 if not even one block fits. */
uint64_t blk_chunk(const struct blkdev *d, uint64_t phys, uint64_t want);
/* A raw read or write of len bytes at byte offset off: 0 and *n (the
 * bytes to move, clamped at the end; 0 at or past the end of a read),
 * C2O_EINVAL (not whole blocks), C2O_EROFS (a write on a read-only device)
 * or C2O_ENOSPC (a write starting at or past the end). */
int blk_clamp(const struct blkdev *d, int write, uint64_t off, uint64_t len, uint64_t *n);

struct c2o_blk_info;
/* devctl on a block device: 0 (INFO filled in *info, *out_len set; or a
 * FLUSH the caller now runs), C2O_EINVAL (wrong len) or C2O_ENOSYS. */
long blk_devctl_check(const struct blkdev *d, uint32_t op, uint64_t len, struct c2o_blk_info *info, size_t *out_len);

#ifdef C2O_KERNEL
/* Add a device (boot only): /dev/<name> appears. 0 or an error. */
int blk_register(struct blkdev *d);
/* D6: a file system takes d. C2O_EBUSY if d, its disk or a partition of
 * it is taken already or open; while taken, opening any of them for
 * writing is refused (C2O_EBUSY). */
int blk_claim(struct blkdev *d);
void blk_unclaim(struct blkdev *d);
/* D6: the block device a /dev node is, or 0. */
struct blkdev *blk_of_vnode(struct vnode *v);
int blk_count(void);
struct blkdev *blk_get(int i);
/* Kernel-side I/O on a buffer in the linear map (contiguous): nsect
 * sectors at sector, split into requests the device takes. 0 or an error. */
int blk_read(struct blkdev *d, uint64_t sector, void *buf, uint64_t nsect);
int blk_write(struct blkdev *d, uint64_t sector, const void *buf, uint64_t nsect);
int blk_flush(struct blkdev *d);
/* D2: read disk d's GPT and add its partitions as /dev/<d>p<slot>: how
 * many (0 with no table), or an error (a damaged table: said on the
 * console; the whole disk stays usable). */
int blk_scan_partitions(struct blkdev *d);
/* D3, boot tests: a block device that is the crash disk (4 KiB blocks,
 * kept in memory, never in /dev). */
struct blkdev *crashdev_new(uint64_t bytes);
uint32_t crashdev_pending(struct blkdev *b);
int crashdev_crash(struct blkdev *b, uint64_t seed);   /* a power cut, then carry on from what survived */
void crashdev_free(struct blkdev *b);
/* Start every virtio-blk device (drivers/virtio_blk.cpp): how many. */
int virtio_blk_start_all(void);
/* Boot tests: make disk i fail as a broken device would. 0 or -1. */
int virtio_blk_test_kill(int i);
/* Boot tests: disk i's next request is never announced to the device, and
 * requests time out after seconds. */
int virtio_blk_test_hold(int i, uint64_t seconds);
#endif

#ifdef __cplusplus
}
#endif
#endif
