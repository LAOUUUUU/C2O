/* The initial file system archive (K6): our own simple format, built by
 * tools/mkinitfs.py, embedded in the kernel image and unpacked into the
 * RAM file system at boot. Little-endian throughout:
 *
 *   header   "C2OINIT1" (8 bytes), u32 version (2), u32 entry count
 *   entry    u32 type (1 file, 2 directory, 3 symbolic link), u32 name
 *            length, u64 size, the name (no NUL), zero padding to 8 bytes,
 *            then size bytes of data (directories: 0), zero padding to 8
 *            bytes. A link's data is the path it leads to: 1 to
 *            C2O_PATH_MAX - 1 bytes, no NUL
 *
 * The archive ends right after the last entry. Names are relative paths
 * ("bin/sh"): components 1..C2O_NAME_MAX bytes, no "." or "..", no empty
 * ones, no NUL, under C2O_PATH_MAX bytes in all. A directory comes before
 * anything inside it. Version 1 had no links; the archive is always built
 * with the kernel that reads it, so only version 2 is taken. */
#ifndef C2O_INITFS_H
#define C2O_INITFS_H
#include <stddef.h>
#include <stdint.h>

#define INITFS_FILE 1
#define INITFS_DIR  2
#define INITFS_LINK 3

struct initfs_iter {
    const uint8_t *base;
    size_t len, pos;
    uint32_t left;                  /* entries still to read */
};

struct initfs_entry {
    int type;
    const char *name;               /* not NUL-terminated */
    size_t name_len;
    const uint8_t *data;
    uint64_t size;
};

/* 0, or -1 if the header is bad. */
int initfs_open(struct initfs_iter *it, const void *base, size_t len);
/* 1 and the next entry, 0 after the last one (the archive ended exactly
 * there), -1 if the archive is damaged. Nothing outside [base, base+len)
 * is ever read. */
int initfs_next(struct initfs_iter *it, struct initfs_entry *e);
#endif
