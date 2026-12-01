/* .c2pack support packs (format 1): a header, a manifest, the payload
 * files and a signature block over header + manifest. The manifest holds a
 * SHA-512 of every file, so the payload is checked by hash. A pure parser:
 * no allocation, every offset bounds-checked, host-tested and fuzzed.
 * Layout and rules: docs/decisions/006-modules-and-packs.md.
 *
 * The pack buffer must be private and unchanging while it is used (kernel
 * memory, never a mapping someone else can write): checks and use read the
 * same bytes. */
#ifndef C2O_C2PACK_H
#define C2O_C2PACK_H
#include <stddef.h>
#include <stdint.h>
#include "c2sig.h"

#define C2PACK_HEADER 64
#define C2PACK_MANIFEST_FIXED 72
#define C2PACK_DEP 48
#define C2PACK_ENTRY 216
#define C2PACK_ALIGN 16
#define C2PACK_MAX_FILES 1024
#define C2PACK_MAX_DEPS 8
#define C2PACK_NAME_MAX 32       /* field size; the name is 1-31 bytes */
#define C2PACK_VERSION_MAX 16    /* 1-15 bytes */
#define C2PACK_PATH_MAX 128      /* 1-127 bytes */
#define C2PACK_ARCH_ARM64 1

enum c2pack_kind { C2PACK_MODULE = 1, C2PACK_LIBRARY = 2, C2PACK_FILE = 3 };

enum {
    C2PACK_OK = 0,
    C2PACK_EARG = -1,
    C2PACK_ESHORT = -2,      /* shorter than its header says, or than a header */
    C2PACK_EMAGIC = -3,      /* not a pack */
    C2PACK_EVERSION = -4,    /* a format this kernel doesn't read */
    C2PACK_EHEADER = -5,     /* sizes don't add up, reserved bytes set, trailing bytes */
    C2PACK_EMANIFEST = -6,   /* bad name, version, counts, kinds, modes, dependencies */
    C2PACK_EPATH = -7,       /* a file path breaks the path rules, or repeats */
    C2PACK_ELAYOUT = -8,     /* files not laid out back to back in the payload, or padding set */
    C2PACK_ESIG = -9,        /* missing or bad signature */
    C2PACK_EKEY = -10,       /* signed by a key we don't trust */
    C2PACK_EHASH = -11,      /* a file's bytes don't match its hash */
};

struct c2pack {
    const uint8_t *buf;
    size_t len;
    const uint8_t *manifest;
    uint32_t manifest_size;
    uint64_t payload_off, payload_size;
    char name[C2PACK_NAME_MAX];
    char version[C2PACK_VERSION_MAX];
    uint64_t serial;           /* only goes up for a given name (anti-rollback) */
    uint32_t module_api;       /* 0 if there is no module */
    int nfiles, ndeps;
    int module;                /* index of the module file, or -1 */
    uint8_t checked[C2PACK_MAX_FILES / 8];   /* files whose hash and padding passed */
};

struct c2pack_file {
    int kind;
    unsigned mode;             /* permission bits, 0777 at most */
    const uint8_t *data;       /* inside the pack buffer; 0 until c2pack_check_file passed */
    uint64_t size;
    const uint8_t *sha512;
    char path[C2PACK_PATH_MAX];
};

struct c2pack_dep {
    char name[C2PACK_NAME_MAX];
    uint64_t min_serial;
};

/* Check the header, then the signature over header + manifest, then the
 * manifest. Payload bytes are not read: a file's data pointer is handed
 * out only once c2pack_check_file (or c2pack_check_payload) has checked
 * its hash and padding. */
int c2pack_open(struct c2pack *p, const void *buf, size_t len, const struct c2sig_key *keys, int nkeys);
int c2pack_file(const struct c2pack *p, int i, struct c2pack_file *f);
int c2pack_dep(const struct c2pack *p, int i, struct c2pack_dep *d);
/* File i's SHA-512 and its padding; on success its data is usable. */
int c2pack_check_file(struct c2pack *p, int i);
/* Every file (the first error is returned). */
int c2pack_check_payload(struct c2pack *p);
#endif
