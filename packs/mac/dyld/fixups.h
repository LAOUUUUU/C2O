/* c2o-dyld (Mac track M2): chained fixups and export tries, as pure code.
 * dyld runs these on images in memory (its own first, before anything has
 * been rebased); the host tests run the same files on buffers and fuzz
 * them under ASan. Nothing here calls out or allocates.
 *
 * Self-rebase rule: dyld calls cf_walk on itself while none of its own
 * pointers are fixed yet, so this code must never read a pointer from
 * static data (no tables of pointers, no switch jump tables: dyld is built
 * with -fno-jump-tables). Code addresses taken at run time and string
 * literals are PC-relative and fine.
 *
 * Formats (public, see docs/modules/mac-dyld.md): the LC_DYLD_CHAINED_FIXUPS
 * blob (version 0), pointer formats 2 (DYLD_CHAINED_PTR_64, targets are
 * unslid addresses) and 6 (DYLD_CHAINED_PTR_64_OFFSET, targets are offsets
 * from the image's mach_header), import formats 1-3, uncompressed names.
 * Our own declarations and code. */
#ifndef C2O_DYLD_FIXUPS_H
#define C2O_DYLD_FIXUPS_H
#include <stddef.h>
#include <stdint.h>

#define CF_SEG_MAX 16
#define CF_PTR_64 2
#define CF_PTR_64_OFFSET 6

/* One segment of an image as it is now in memory. */
struct cf_seg {
    uint64_t vmaddr, vmsize;     /* unslid, as the load command says */
    uint8_t *mem;                /* where its first byte is now (vmaddr + slide in dyld) */
    int writable;                /* fixups may land here */
};

struct cf_image {
    const uint8_t *blob;         /* the LC_DYLD_CHAINED_FIXUPS data */
    uint64_t blob_size;
    const struct cf_seg *seg;    /* every LC_SEGMENT_64, in load-command order */
    uint32_t nseg;
    uint64_t base;               /* unslid address of the mach_header (__TEXT's vmaddr) */
    uint64_t slide;              /* runtime address = unslid + slide */
    /* Optional (0 = none): told about every bind as it is written. Set at
     * run time, never from static data (the self-rebase rule above). */
    void (*bind_seen)(void *ctx, uint8_t *at, uint32_t ordinal);
    void *ctx;
};

enum cf_err {
    CF_OK = 0,
    CF_E_HEADER,                 /* blob too short, unknown version, offsets outside it */
    CF_E_SYMBOLS_FORMAT,         /* compressed symbol names */
    CF_E_IMPORTS,                /* import table outside the blob, unknown import format */
    CF_E_NAME,                   /* an import's name outside the pool or not NUL-terminated */
    CF_E_STARTS,                 /* starts_in_image / starts_in_segment malformed */
    CF_E_SEG_COUNT,              /* starts_in_image disagrees with the segments */
    CF_E_FORMAT,                 /* a pointer format we don't take (arm64e, 32-bit, kernel, cache) */
    CF_E_PAGE,                   /* page size, page count or a page start outside the segment */
    CF_E_LOCATION,               /* a fixup outside its page, its segment, or in a read-only segment */
    CF_E_RESERVED,               /* reserved bits set in a pointer */
    CF_E_TARGET,                 /* a rebase target outside the image */
    CF_E_ORDINAL,                /* a bind to an import that isn't in the table */
    CF_E_NO_BINDS,               /* a bind where none may be (dyld's own fixups) */
    CF_E_COUNT
};

/* One import: its library ordinal (1.. = LC_LOAD_DYLIB order, 0 = self,
 * -1 = main program, -2 = flat lookup, -3 = weak lookup), weak flag, name
 * and addend. */
struct cf_import {
    int ordinal;
    int weak;
    const char *name;
    int64_t addend;
};

/* Check the blob's header and import table: 0, or -CF_E_*. *count gets the
 * number of imports. */
int cf_check(const struct cf_image *im, uint32_t *count);
/* Import i (cf_check first): 0, or -CF_E_*. */
int cf_import(const struct cf_image *im, uint32_t i, struct cf_import *out);
/* Walk every chain and write every fixup: rebases slid, binds = value[ordinal]
 * plus the pointer's own addend (the import's addend is already in value[]).
 * nvalue 0 refuses any bind. *done gets the number of fixups written (also
 * on failure: what was written before the bad one). 0, or -CF_E_*. */
int cf_walk(const struct cf_image *im, const uint64_t *value, uint32_t nvalue, uint64_t *done);

/* ---- export tries (LC_DYLD_EXPORTS_TRIE) ---- */
#define TRIE_KIND_MASK 0x03
#define TRIE_KIND_REGULAR 0x00
#define TRIE_KIND_THREAD_LOCAL 0x01
#define TRIE_KIND_ABSOLUTE 0x02
#define TRIE_WEAK 0x04
#define TRIE_REEXPORT 0x08
#define TRIE_STUB_AND_RESOLVER 0x10
#define TRIE_STATIC_RESOLVER 0x20

struct trie_export {
    uint64_t flags;
    uint64_t value;              /* offset from the mach_header, or the absolute value; re-export: the ordinal */
    uint64_t other;              /* resolver offset (stub and resolver) */
    const char *reexport_name;   /* re-export under another name ("" = same name), inside the trie */
};
/* Find name: 1 found, 0 not there, -1 malformed trie. Every read stays in
 * [trie, trie + size); the walk takes at most size steps. */
int trie_find(const uint8_t *trie, uint64_t size, const char *name, struct trie_export *out);

/* Little helpers shared with dyld.c (unaligned, little-endian). */
static inline uint32_t cf_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint64_t cf_rd64(const uint8_t *p) { return cf_rd32(p) | (uint64_t)cf_rd32(p + 4) << 32; }
#endif
