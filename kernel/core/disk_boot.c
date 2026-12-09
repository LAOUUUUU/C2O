/* /data at boot and mounts from user space (disk lane D6; decision 027).
 * Our own code. */
#include "blk.h"
#include "c2fs.h"
#include "c2o_abi.h"
#include "disk_boot.h"
#include "fdt.h"
#include "gpt.h"
#include "kernel.h"
#include "pack.h"
#include "path.h"
#include "vfs.h"

static char data_opt[16];        /* c2o.data=VALUE, or "" */

void disk_boot_option(const struct fdt *f) {
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len = 0;
    const char *a = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    static const char key[] = "c2o.data=";
    for (uint32_t i = 0; a && i + sizeof key - 1 <= len; i++) {
        if ((i && a[i - 1] != ' ') || memcmp(a + i, key, sizeof key - 1)) continue;
        uint32_t s = i + sizeof key - 1, n = 0;
        while (s + n < len && a[s + n] && a[s + n] != ' ' && n + 1 < sizeof data_opt) n++;
        memcpy(data_opt, a + s, n);
        data_opt[n] = 0;
    }
}

/* The device c2o.data= names, else the first partition of type c2o-data. */
static struct blkdev *data_device(void) {
    uint8_t want[16];
    gpt_guid_parse(GPT_TYPE_C2O_DATA, want);
    for (int i = 0; i < blk_count(); i++) {
        struct blkdev *b = blk_get(i);
        if (data_opt[0] ? !strcmp(b->name, data_opt) : b->parent && !memcmp(b->type, want, 16)) return b;
    }
    return 0;
}

static struct vnode *pin;                            /* /data/packs while the packs live there */

int disk_boot(void) {
    if (!strcmp(data_opt, "none")) {
        kprintf("c2o: disk: c2o.data=none: /data not mounted\n");
        return 0;
    }
    struct blkdev *d = data_device();
    if (!d) {
        if (data_opt[0]) kprintf("c2o: disk: c2o.data=%s: no such device; /data not mounted\n", data_opt);
        else if (blk_count()) kprintf("c2o: disk: no c2o-data partition; /data not mounted\n");
        return 0;                                    /* no disk at all: nothing to say */
    }
    int r = c2fs_mount(d, "/data", 0);
    if (r) {
        kprintf("c2o: disk: /dev/%s doesn't mount at /data (%d)\n", d->name, r);
        return 0;
    }
    struct c2o_statfs st;
    if (vfs_statfs("/", "/data", 5, &st) || (st.flags & C2O_FS_RDONLY)) {
        kprintf("c2o: pack: /data is read-only: packs stay in memory this boot\n");
        return 1;
    }
    int made = vfs_mkdir("/", "/data/packs", 11);
    if (made && made != C2O_EEXIST) {
        kprintf("c2o: pack: can't make /data/packs (%d): packs stay in memory this boot\n", made);
        return 1;
    }
    if ((r = vfs_symlink("/", "/data/packs", 11, PACK_ROOT, sizeof PACK_ROOT - 1))) {
        kprintf("c2o: pack: can't link %s to /data/packs (%d): packs stay in memory this boot\n", PACK_ROOT, r);
        return 1;
    }
    int n = pack_boot("/data/packs");
    if (n < 0) {
        kprintf("c2o: pack: /data/packs unusable (%d): packs aren't kept this boot\n", n);
        return 1;
    }
    /* The store stays reachable for the whole boot: this reference keeps
     * the volume busy, so umount /data is refused (review D6). */
    if (vfs_vnode("/", "/data/packs", 11, &pin)) pin = 0;
    kprintf("c2o: pack: packs live in /data/packs (%d reloaded)\n", n);
    return 1;
}

void disk_unpin(void) {
    pack_detach();
    if (pin) vfs_vnode_put(pin);
    pin = 0;
}

int disk_mount(const char *cwd, const char *src, size_t slen, const char *path, size_t plen, unsigned kind,
               unsigned flags) {
    if (kind != C2O_FSK_C2FS || (flags & ~(unsigned)C2O_MOUNT_RDONLY)) return C2O_EINVAL;
    struct vnode *v;
    int r = vfs_vnode(cwd, src, slen, &v);
    if (r) return r;
    struct blkdev *d = blk_of_vnode(v);
    vfs_vnode_put(v);
    if (!d) return C2O_EINVAL;                       /* not a block device */
    char *abs = path_get();
    if (!abs) return C2O_ENOMEM;
    r = vfs_resolve_dir(cwd, path, plen, abs);       /* an existing directory, canonical */
    if (!r) r = c2fs_mount(d, abs, flags & C2O_MOUNT_RDONLY ? C2FS_MOUNT_RO : 0);
    path_put(abs);
    return r;
}
