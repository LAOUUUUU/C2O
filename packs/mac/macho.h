/* Mach-O for the Darwin personality (Mac track M1). A pure parser: no
 * kernel calls, so the host tests run it as is. It turns a static arm64
 * Mach-O executable (thin, or one slice of a fat file) into the kernel's
 * format-neutral exec_image, or says exactly why it can't. The rules are
 * in research/mac-track/RESEARCH.md (recommendation 2) and
 * docs/modules/mac-darwin.md. Field layouts are our own declarations of
 * the public Mach-O format (see docs/CLEANROOM.md). */
#ifndef C2O_MACHO_H
#define C2O_MACHO_H
#include <stddef.h>
#include <stdint.h>
#include "binfmt.h"

/* Magic numbers: thin files are little-endian here, fat headers big-endian. */
#define MH_MAGIC_64      0xfeedfacfu
#define MH_MAGIC         0xfeedfaceu
#define FAT_MAGIC        0xcafebabeu
#define FAT_MAGIC_64     0xcafebabfu
#define MACHO_FAT_MAX    16             /* slices we accept in a fat file */

#define CPU_ARCH_ABI64      0x01000000u
#define CPU_TYPE_X86_64     0x01000007u
#define CPU_TYPE_ARM64      0x0100000cu
#define CPU_SUBTYPE_MASK    0xff000000u /* capability bits, not the subtype */
#define CPU_SUBTYPE_ARM64_ALL 0u
#define CPU_SUBTYPE_ARM64_V8  1u
#define CPU_SUBTYPE_ARM64E    2u

#define MH_EXECUTE  2u
#define MH_DYLINKER 7u
#define MH_PIE      0x200000u

#define LC_REQ_DYLD 0x80000000u

#define MACHO_PAGE  0x4000ull           /* Darwin arm64 pages: 16 KiB */
/* M2: where a dynamic program goes. Its __PAGEZERO starts at the slide,
 * __TEXT at 0x100000000 + slide. Fixed in M2 (random once K10 has a
 * CSPRNG); the kernel may still pick another slide if this one is taken. */
#define MACHO_MAIN_SLIDE 0x4000000ull     /* 64 MiB */
#define MACHO_STACK_DEFAULT (8ull << 20) /* a Mac main thread's stack: 8 MiB */
/* The only dyld a program may ask for; ours is mapped in its place. */
#define MACHO_DYLD_NAME "/usr/lib/dyld"
#define MACHO_SEG_MAX 16                /* LC_SEGMENT_64 commands we read */

/* Why a file was refused (macho_load returns minus one of these). */
enum macho_err {
    MACHO_OK = 0,
    MACHO_E_SHORT,          /* shorter than its header */
    MACHO_E_MAGIC,          /* not a Mach-O file */
    MACHO_E_FAT_COUNT,      /* fat: no slices, or more than MACHO_FAT_MAX */
    MACHO_E_FAT_TABLE,      /* fat: the table runs past the end of the file */
    MACHO_E_FAT_BOUNDS,     /* fat: a slice outside the file */
    MACHO_E_FAT_ALIGN,      /* fat: a slice not aligned as its entry says */
    MACHO_E_FAT_OVERLAP,    /* fat: slices overlap each other or the table */
    MACHO_E_FAT_HEADER,     /* fat: a slice's own header disagrees with its entry */
    MACHO_E_FAT_DUP,        /* fat: two arm64 slices */
    MACHO_E_ARM64E,         /* arm64e only: needs pointer authentication */
    MACHO_E_INTEL,          /* x86-64 only: needs the x86-64 translator */
    MACHO_E_NO_ARM64,       /* no arm64 code at all */
    MACHO_E_SUBTYPE,        /* an arm64 subtype we don't know */
    MACHO_E_FILETYPE,       /* not an executable (library, bundle, object, dyld...) */
    MACHO_E_CMDS,           /* the load commands don't fit the file */
    MACHO_E_CMDSIZE,        /* a load command's size is wrong */
    MACHO_E_CMD_DUP,        /* a command allowed once appears twice */
    MACHO_E_REQ_DYLD,       /* an unknown command marked LC_REQ_DYLD */
    MACHO_E_NEEDS_DYLD,     /* libraries, fixups or LC_MAIN without LC_LOAD_DYLINKER */
    MACHO_E_ENTRY_BOTH,     /* both LC_MAIN and LC_UNIXTHREAD */
    MACHO_E_THREAD,         /* LC_THREAD, or an LC_UNIXTHREAD we can't read */
    MACHO_E_NO_ENTRY,       /* no LC_UNIXTHREAD */
    MACHO_E_ENTRY,          /* the entry point isn't in executable code */
    MACHO_E_SEGSIZE,        /* an LC_SEGMENT_64 whose size doesn't match its sections */
    MACHO_E_SEG_FILE,       /* a segment's file bytes outside the file, or more than its size */
    MACHO_E_SEG_ALIGN,      /* a segment not 16 KiB aligned */
    MACHO_E_SEG_PROT,       /* W+X, unknown bits, more than maxprot, or no access with file bytes */
    MACHO_E_SEG_RANGE,      /* a segment outside the user address range */
    MACHO_E_SEG_OVERLAP,    /* two segments overlap */
    MACHO_E_SEG_COUNT,      /* more than MACHO_SEG_MAX segment commands */
    MACHO_E_SEG_BIG,        /* the segments add up to more than USER_IMAGE_MAX */
    MACHO_E_SEG_DUP,        /* two segments with the same name */
    MACHO_E_PROTECTED,      /* a segment flagged SG_PROTECTED_VERSION_1 */
    MACHO_E_ENCRYPTED,      /* LC_ENCRYPTION_INFO with a non-zero cryptid */
    MACHO_E_TEXT,           /* no __TEXT at file offset 0 holding the header */
    MACHO_E_PLATFORM,       /* built for iOS, Mac Catalyst, ...: not macOS */
    MACHO_E_SIGNATURE,      /* the code signature isn't inside __LINKEDIT */
    MACHO_E_PIE,            /* a static PIE: nothing would relocate it */
    MACHO_E_OBSOLETE,       /* an obsolete load command, or a 32-bit LC_SEGMENT */
    MACHO_E_DYLD_NAME,      /* M2: LC_LOAD_DYLINKER names another dyld */
    MACHO_E_NOT_PIE,        /* M2: a dynamic program or dyld without MH_PIE */
    MACHO_E_DYLD_FILE,      /* M2: a dyld file (MH_DYLINKER) that isn't shaped like ours */
    MACHO_E_STACK,          /* M2: LC_MAIN asks for a stack over EXEC_STACK_MAX */
    MACHO_E_COUNT
};

/* What M2 accepts (docs/modules/mac-darwin.md has the full rules):
 *   - a static program (M1): LC_UNIXTHREAD, no dyld, not PIE: fixed image;
 *   - a dynamic program: MH_EXECUTE, MH_PIE, LC_MAIN, LC_LOAD_DYLINKER
 *     naming /usr/lib/dyld: IMG_RELOC (16 KiB steps) at MACHO_MAIN_SLIDE,
 *     entry = __TEXT + LC_MAIN's offset (dyld starts first, set by the
 *     personality), an 8 MiB stack unless LC_MAIN asks for one;
 *   - our dyld: MH_DYLINKER, MH_PIE, LC_ID_DYLINKER, an entry (LC_MAIN or
 *     LC_UNIXTHREAD), no libraries and no LC_LOAD_DYLINKER: IMG_RELOC.
 * The kernel never applies fixups: dyld does, its own included. */

/* 1 if the first len bytes (at most BINFMT_PROBE_BYTES) look like a thin
 * arm64 or x86-64 Mach-O, or a fat file with a plausible first entry. The
 * fat test is a heuristic (a Java class file starts with 0xcafebabe too:
 * its version makes the slice count too big); load decides. */
int macho_probe(const void *head, size_t len);

/* Fill img from the whole file: 0, or -MACHO_E_*. img->personality is
 * "darwin". Segment offsets count from the start of the file (fat slices
 * included). __PAGEZERO and other no-access, no-file segments become
 * SEG_RESERVE reservations: nothing is ever mapped there. */
int macho_load(const void *file, size_t len, struct exec_image *img);

/* A short English reason for -MACHO_E_* (or MACHO_E_*). */
const char *macho_strerror(int err);
#endif
