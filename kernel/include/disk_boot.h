/* Disk lane D6 (decision 027): /data at boot and mounts from user space.
 * Our own code. */
#ifndef C2O_DISK_BOOT_H
#define C2O_DISK_BOOT_H
#include <stddef.h>

struct fdt;

/* Remember the c2o.data= boot option: "none" (nothing mounted), a device
 * name ("vd0p4"), or absent (the first partition of type c2o-data). */
void disk_boot_option(const struct fdt *f);

/* Mount /data read-write from that device (c2fs; its journal replayed),
 * then keep the packs on it: /packs becomes a link to /data/packs, and
 * the packs saved there are installed again. 1 if /data is mounted. */
int disk_boot(void);

/* Tests only: packs stop being kept on /data and /data can be unmounted. */
void disk_unpin(void);

/* The mount call (SYS_MOUNT): src a block device (/dev/vdNpM), path an
 * existing directory, kind C2O_FSK_C2FS, flags C2O_MOUNT_RDONLY or 0. */
int disk_mount(const char *cwd, const char *src, size_t slen, const char *path, size_t plen, unsigned kind,
               unsigned flags);
#endif
