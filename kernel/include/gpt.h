/* GPT partition tables, read side (disk lane D2, decision 027,
 * docs/modules/disk.md). The layout (protective MBR, header at LBA 1 and
 * its backup at the last LBA, 128-byte entries, CRC32 over header and
 * entry array, mixed-endian GUIDs) is the UEFI specification's chapter 5
 * as summarised in research/persistent-disk; it is checked by observation
 * both ways: images macOS's `diskutil image create` makes are read by
 * this code, and images tools/mkdisk.py makes are read by macOS. Pure, host-tested
 * (tests/host/test_gpt.c) and fuzzed. Our own code. */
#ifndef C2O_GPT_H
#define C2O_GPT_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define GPT_MAX_PARTS 128          /* entries we keep (slots past this are ignored if unused, refused if used) */
#define GPT_ARRAY_MAX (64 * 1024)  /* the largest entry array we read (512 entries of 128; 16 KiB is usual) */
#define GPT_NAME_MAX 112           /* UTF-8 of a 36-unit UTF-16 name (at most 108 bytes) and a NUL */

struct gpt_part {
    uint32_t slot;                 /* 1-based entry number: /dev/vd0p<slot> */
    uint8_t type[16], uniq[16];    /* GUIDs as stored (mixed endian) */
    uint64_t first, last;          /* LBAs, inclusive */
    uint64_t attrs;
    char name[GPT_NAME_MAX];       /* UTF-8, NUL-terminated */
};

#define GPT_FROM_PRIMARY 1
#define GPT_FROM_BACKUP 2

struct gpt_info {
    int from;                      /* GPT_FROM_*: which copy was used */
    int primary_ok, backup_ok;
    uint8_t disk_guid[16];
    uint64_t first_usable, last_usable;
    uint32_t nparts;               /* used entries, in slot order */
    struct gpt_part part[GPT_MAX_PARTS];
};

/* Read count blocks at lba into buf: 0 or an error. */
typedef int (*gpt_read_fn)(void *ctx, uint64_t lba, uint32_t count, void *buf);

/* The table on a disk of nblocks blocks of bs bytes (512 or 4096).
 * scratch: GPT_ARRAY_MAX + bs bytes. 0 and *out; C2O_ENOENT if neither
 * copy has the "EFI PART" signature (no GPT); C2O_EINVAL if there is one
 * but no copy is valid (bad CRC, out-of-range fields, entries outside the
 * usable area, overlapping or reversed partitions); a read error only
 * when neither copy could be used. Partition names come back with
 * control characters as '?'. */
int gpt_read(gpt_read_fn rd, void *ctx, uint32_t bs, uint64_t nblocks, uint8_t *scratch, struct gpt_info *out);

/* "F359ADB1-9FAC-4743-9815-453774FE5426" (either case) → 16 bytes as
 * stored on disk: 0 or -1. And back (37 bytes with the NUL). */
int gpt_guid_parse(const char *s, uint8_t out[16]);
void gpt_guid_format(const uint8_t g[16], char out[37]);

/* CRC-32 (the IEEE 802.3 / zlib one, as GPT uses) and CRC-32C
 * (Castagnoli, for c2fs): crc = 0 to start, feed pieces in turn. */
uint32_t crc32_ieee(uint32_t crc, const void *p, size_t n);
uint32_t crc32c(uint32_t crc, const void *p, size_t n);

/* C2O's partition types (decision 027) and the two others we name. */
#define GPT_TYPE_C2O_BOOTCTL "F359ADB1-9FAC-4743-9815-453774FE5426"
#define GPT_TYPE_C2O_SYS     "A045FE7E-6317-45DC-A8CC-B9427C4F83B8"
#define GPT_TYPE_C2O_DATA    "11D6E0B3-CBDD-4C7D-B5B4-703C578CD5D8"
#define GPT_TYPE_BASIC_DATA  "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
#define GPT_TYPE_ESP         "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
/* A short name for a type: "c2o-data", "basic-data", ... or "other". */
const char *gpt_type_name(const uint8_t type[16]);

#ifdef __cplusplus
}
#endif
#endif
