/* The crash disk (disk lane D3, decision 027): a block device in memory
 * that remembers which writes a power cut could still lose, and makes the
 * disk as it could be after one. The rules are virtio-blk's (VIRTIO 1.3,
 * 5.2.6): a completed write is durable only once a FLUSH sent after it has
 * completed; until then it may be lost, and writes not separated by a
 * flush may land in any order; a write of a block may land torn, sector
 * by sector (512 bytes). Pure: the host tests of the buffer cache, the
 * boot-control block and c2fs's journal stand on it, and the kernel's
 * c2o.test=disk-crash shim uses it too. Our own code. */
#ifndef C2O_CRASHDISK_H
#define C2O_CRASHDISK_H
#include <stddef.h>
#include <stdint.h>

/* Memory for the model: the host passes malloc/free, the kernel its own. */
struct cd_mem {
    void *(*alloc)(size_t n);
    void (*free)(void *p);
};

struct cd_write {
    uint64_t blk;
    uint8_t *data;               /* bs bytes */
};

struct crashdisk {
    uint32_t bs;                 /* block size: 512 or 4096 */
    uint64_t nblocks;
    uint8_t *durable;            /* the disk as of the last completed flush */
    uint8_t *current;            /* what reads see now */
    struct cd_write *log;        /* writes since that flush, in the order they completed */
    uint32_t nlog, caplog;
    uint64_t writes, flushes;    /* counts, for tests */
    struct cd_mem mem;
};

/* 0, or -1 (no memory, or a bad size). Every block starts zeroed. */
int cd_init(struct crashdisk *d, uint32_t bs, uint64_t nblocks, struct cd_mem mem);
void cd_fini(struct crashdisk *d);
/* One block: 0, or -1 (outside the disk, or no memory for the log). */
int cd_write(struct crashdisk *d, uint64_t blk, const void *data);
int cd_read(const struct crashdisk *d, uint64_t blk, void *out);
/* Everything written before it is durable. */
void cd_flush(struct crashdisk *d);
/* Writes a crash could still lose. */
uint32_t cd_pending(const struct crashdisk *d);

/* What survives a crash, per pending write (index into the log). */
#define CD_LOST 0
#define CD_KEPT 1
#define CD_TORN 2                /* only the sectors in torn[i] (bit k = sector k) landed */

/* The disk after a crash into out (nblocks * bs bytes): the durable image,
 * then each pending write applied as fate[i] says (fate 0: all lost), in
 * log order. torn may be 0 if no fate is CD_TORN. */
void cd_crash_image(const struct crashdisk *d, uint8_t *out, const uint8_t *fate, const uint32_t *torn);
/* The same, applying the writes in the order order[] gives (a permutation
 * of 0..pending-1): writes not separated by a flush may land in any order,
 * so of two kept writes to one block the older may be the one left. */
void cd_crash_ordered(const struct crashdisk *d, uint8_t *out, const uint8_t *fate, const uint32_t *torn,
                      const uint32_t *order);
/* The same, from a number: bit i of which keeps write i (i < 64), no tearing. */
void cd_crash_subset(const struct crashdisk *d, uint8_t *out, uint64_t which);
/* After a crash: the image out becomes the disk, durable, nothing pending
 * (to boot again from it). */
void cd_restart(struct crashdisk *d, const uint8_t *image);
#endif
