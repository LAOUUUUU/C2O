/* Binary format registry. Each format (ELF now; Mach-O and PE later, as Hub
 * packs) supplies a probe that looks at the first bytes of a file and a
 * loader that turns the file into a format-neutral exec_image; the process
 * code maps that image. Formats are tried in the order they registered. */
#ifndef C2O_BINFMT_H
#define C2O_BINFMT_H
#include <stddef.h>
#include <stdint.h>

#define EXEC_MAX_SEGS 8
#define BINFMT_MAX 8
#define BINFMT_PROBE_BYTES 256   /* probes get at most this much of the file */
#define PERSONALITY_NAME_MAX 16

#define SEG_R 1
#define SEG_W 2
#define SEG_X 4

struct exec_seg {
    uint64_t vaddr, memsz;      /* where it goes and how big (memsz >= filesz) */
    uint64_t offset, filesz;    /* the bytes it takes from the file; the rest is zero */
    unsigned flags;             /* SEG_R/W/X, never W and X together */
};

struct exec_image {
    uint64_t entry;
    int nseg;
    struct exec_seg seg[EXEC_MAX_SEGS];
    char personality[PERSONALITY_NAME_MAX];   /* the ABI the program asks for */
};

struct binfmt {
    const char *name;
    /* 1 if the head of a file looks like this format, else 0. Runs under
     * the registry lock with interrupts off: quick, and no registry calls. */
    int (*probe)(const void *head, size_t len);
    /* Fill img from the whole file: 0, or a negative error (format-specific). */
    int (*load)(const void *file, size_t len, struct exec_image *img);
};

/* 0, or -1 if the table is full, fmt is incomplete or already there. */
int binfmt_register(const struct binfmt *fmt);
/* The first registered format whose probe accepts the head, or 0. */
const struct binfmt *binfmt_find(const void *head, size_t len);
void binfmt_reset(void);   /* tests */
/* K7: a format found with a use held (a module that owns it can't unload
 * until binfmt_put), and removal: 0, REG_ENOENT, or REG_EBUSY while used. */
const struct binfmt *binfmt_get(const void *head, size_t len);
void binfmt_put(const struct binfmt *fmt);
int binfmt_unregister(const struct binfmt *fmt);
#endif
