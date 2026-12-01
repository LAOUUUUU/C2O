/* Binary format registry. Each format (ELF built in; Mach-O and PE as Hub
 * packs) supplies a probe that looks at the first bytes of a file, a loader
 * that turns the file into a format-neutral exec_image, and optionally a
 * fixup that relocates the image once the kernel has mapped it at a slide.
 * The exec code (exec.c) maps images; formats never touch page tables.
 * Formats are tried in the order they registered.
 *
 * K8 (module API 2): up to 64 segments, reservations, relocatable images
 * with a slide, a fixup step, stack sizes from the image. Every image a
 * loader returns is checked again by exec_image_check before anything is
 * mapped, so a format's loader can't weaken the kernel's rules. */
#ifndef C2O_BINFMT_H
#define C2O_BINFMT_H
#include <stddef.h>
#include <stdint.h>

#define EXEC_MAX_SEGS 64
#define BINFMT_MAX 8
#define BINFMT_PROBE_BYTES 256   /* probes get at most this much of the file */
#define PERSONALITY_NAME_MAX 16

#define SEG_R 1
#define SEG_W 2
#define SEG_X 4
/* A reservation (Mach-O __PAGEZERO): nothing is mapped and nothing may
 * ever be mapped there. R/W/X must be clear and filesz 0. It may start at
 * 0, counts toward neither USER_IMAGE_MAX nor the user range minimum. */
#define SEG_RESERVE 8

/* exec_image.flags */
#define IMG_RELOC 1              /* may be placed at a slide (fixup relocates it) */

#define EXEC_ALIGN_DEFAULT 0x10000ull   /* slide step when align is 0 (64 KiB) */
#define EXEC_STACK_MAX (256ull << 20)   /* stack_size cap */

struct exec_seg {
    uint64_t vaddr, memsz;      /* where it goes and how big (memsz >= filesz) */
    uint64_t offset, filesz;    /* the bytes it takes from the file; the rest is zero */
    unsigned flags;             /* SEG_R/W/X (never W and X), or SEG_RESERVE alone */
    unsigned maxflags;          /* the most mprotect may grant later (part b); 0 = R|W|X */
};

struct exec_image {
    uint64_t entry;             /* unslid; must lie in an executable segment */
    uint32_t flags;             /* IMG_* */
    int nseg;
    uint64_t align;             /* IMG_RELOC: slide step, a power of two >= 4 KiB (0: 64 KiB) */
    uint64_t slide;             /* IMG_RELOC: the slide asked for; the kernel may pick another */
    uint64_t stack_size;        /* bytes of stack address space, 0 = the personality's default */
    uint64_t stack_commit;      /* of which mapped at start (part a: all of it), 0 = default */
    char personality[PERSONALITY_NAME_MAX];   /* the ABI the program asks for */
    struct exec_seg seg[EXEC_MAX_SEGS];
};

struct exec_ctx;

struct binfmt {
    const char *name;
    /* 1 if the head of a file looks like this format, else 0. Runs under
     * the registry lock with interrupts off: quick, and no registry calls. */
    int (*probe)(const void *head, size_t len);
    /* Fill img from the whole file: 0, or a negative error (format-specific). */
    int (*load)(const void *file, size_t len, struct exec_image *img);
    /* Optional: the image is mapped at vaddr + slide (pages hold the file's
     * bytes and zeros, not yet executable by anyone); relocate it through
     * the exec services (exec_read/exec_write). 0, or a negative error
     * (the exec fails). Called for every image of this format, slide 0
     * included. */
    int (*fixup)(struct exec_ctx *x, const void *file, size_t len, const struct exec_image *img,
                 uint64_t slide);
};

/* exec_image_check results */
enum {
    EXEC_IMG_OK = 0,
    EXEC_IMG_ENSEG = -1,     /* no mapped segment, or more than EXEC_MAX_SEGS */
    EXEC_IMG_EFILE = -2,     /* a segment's bytes lie outside the file, or filesz > memsz */
    EXEC_IMG_ERANGE = -3,    /* outside the user range, empty, or wraps */
    EXEC_IMG_EWX = -4,       /* W+X, unknown flags, flags beyond maxflags, a reservation with access */
    EXEC_IMG_EOVERLAP = -5,  /* two segments share a page */
    EXEC_IMG_EBIG = -6,      /* more than USER_IMAGE_MAX of mapped segments, or a stack over EXEC_STACK_MAX */
    EXEC_IMG_EENTRY = -7,    /* entry not 4-aligned or not in an executable segment */
    EXEC_IMG_EALIGN = -8,    /* align not a power of two >= 4 KiB, or slide not a multiple of it */
    EXEC_IMG_ENAME = -9,     /* personality name empty or not NUL-terminated */
};
/* Check an image as a loader returned it, placed at slide (0 for a fixed
 * image), for a file of file_len bytes. need_entry: the entry must lie in
 * an executable segment (exec may start elsewhere, e.g. an interpreter,
 * then the final start address is checked against the address space). */
int exec_image_check(const struct exec_image *img, size_t file_len, uint64_t slide, int need_entry);
/* The page-rounded span [lo, hi) of the image's segments (reservations
 * included) before sliding. 0, or -1 if it has none. */
int exec_image_span(const struct exec_image *img, uint64_t *lo, uint64_t *hi);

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
