/* A block device that is the crash disk (disk lane D3, decision 027): for
 * boot tests only (c2o.test=disk-crash). Requests land in the model
 * (crashdisk.c) as whole 4 KiB blocks; crashdev_crash makes the disk a
 * power cut could leave (pending writes kept, lost or torn at random) and
 * carries on from it, as a reboot would. Never in /dev. Our own code. */
#include "blk.h"
#include "c2o_abi.h"
#include "crashdisk.h"
#include "kernel.h"
#include "kfmt.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "vm.h"

#define CBS 4096

struct crashdev {
    struct blkdev bd;              /* first */
    struct crashdisk cd;
    struct kmutex lock;
    uint8_t stage[CBS];
};

static int cd_submit(struct blkdev *b, int op, uint64_t sector, const struct blkseg *s, int nseg) {
    struct crashdev *c = (struct crashdev *)b;
    if (op == BLK_FLUSH) {
        kmutex_lock(&c->lock);
        cd_flush(&c->cd);
        kmutex_unlock(&c->lock);
        return 0;
    }
    if (sector % (CBS / 512)) return C2O_EINVAL;
    uint64_t blk = sector / (CBS / 512);
    uint32_t at = 0;                          /* bytes into the current block */
    int r = 0;
    kmutex_lock(&c->lock);
    for (int i = 0; i < nseg && !r; i++) {
        uint8_t *p = (uint8_t *)(uintptr_t)phys_to_virt(s[i].phys);
        for (uint32_t done = 0; done < s[i].len && !r;) {
            uint32_t n = s[i].len - done < CBS - at ? s[i].len - done : CBS - at;
            if (op == BLK_READ) {
                if (!at && cd_read(&c->cd, blk, c->stage)) r = C2O_EINVAL;
                else memcpy(p + done, c->stage + at, n);
            } else {
                memcpy(c->stage + at, p + done, n);
            }
            at += n;
            done += n;
            if (at == CBS) {
                if (op == BLK_WRITE && cd_write(&c->cd, blk, c->stage)) r = blk >= c->cd.nblocks ? C2O_EINVAL : C2O_ENOMEM;
                blk++;
                at = 0;
            }
        }
    }
    kmutex_unlock(&c->lock);
    return at ? C2O_EINVAL : r;              /* whole blocks only */
}

static void *k_alloc(size_t n) { return kmalloc(n); }

struct blkdev *crashdev_new(uint64_t bytes) {
    struct crashdev *c = kmalloc(sizeof *c);
    if (!c) return 0;
    memset(c, 0, sizeof *c);
    struct cd_mem mem = { k_alloc, kfree };
    if (cd_init(&c->cd, CBS, bytes / CBS, mem)) {
        kfree(c);
        return 0;
    }
    c->lock = (struct kmutex)KMUTEX_INIT("crashdev");
    ksnprintf(c->bd.name, sizeof c->bd.name, "crash0");
    c->bd.sectors = bytes / CBS * (CBS / 512);
    c->bd.block_size = CBS;
    c->bd.max_sectors = 128;
    c->bd.max_seg_bytes = 4096;
    c->bd.max_segs = 16;
    c->bd.writeback = 1;
    c->bd.submit = cd_submit;
    return &c->bd;
}

uint32_t crashdev_pending(struct blkdev *b) { return cd_pending(&((struct crashdev *)b)->cd); }

/* A power cut: each pending write kept, lost or torn by the seed. */
int crashdev_crash(struct blkdev *b, uint64_t seed) {
    struct crashdev *c = (struct crashdev *)b;
    kmutex_lock(&c->lock);
    uint32_t n = cd_pending(&c->cd);
    uint8_t *fate = kmalloc(n + 1);
    uint32_t *torn = kmalloc((n + 1) * sizeof *torn), *order = kmalloc((n + 1) * sizeof *order);
    uint8_t *img = kmalloc((size_t)(c->cd.nblocks * CBS));
    if (!fate || !torn || !order || !img) {
        kfree(fate); kfree(torn); kfree(order); kfree(img);
        kmutex_unlock(&c->lock);
        return C2O_ENOMEM;
    }
    uint64_t x = seed | 1;
    for (uint32_t i = 0; i < n; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        fate[i] = (uint8_t)(x % 3);
        torn[i] = (uint32_t)(x >> 8) & 0xff;
        order[i] = i;
    }
    for (uint32_t i = n; i > 1; i--) {             /* and they land in any order */
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint32_t j = (uint32_t)(x % i), t = order[i - 1];
        order[i - 1] = order[j];
        order[j] = t;
    }
    cd_crash_ordered(&c->cd, img, fate, torn, order);
    cd_restart(&c->cd, img);
    kfree(fate); kfree(torn); kfree(order); kfree(img);
    kmutex_unlock(&c->lock);
    return 0;
}

void crashdev_free(struct blkdev *b) {
    struct crashdev *c = (struct crashdev *)b;
    cd_fini(&c->cd);
    kfree(c);
}
