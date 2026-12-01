/* ELF64 static executables for AArch64 (the ELF spec and its AArch64
 * supplement). A pure parser: no allocation, every offset bounds-checked,
 * host-tested and fuzzed. K8: also static position-independent executables
 * (ET_DYN with only R_AARCH64_RELATIVE relocations and no interpreter):
 * they load as IMG_RELOC images and elf_relocate applies their
 * relocations at the slide the kernel picked. */
#ifndef C2O_ELF_H
#define C2O_ELF_H
#include "binfmt.h"

enum {
    ELF_OK = 0,
    ELF_ESHORT = -1,     /* shorter than the header or a table it names */
    ELF_EMAGIC = -2,     /* not ELF */
    ELF_ECLASS = -3,     /* not 64-bit little-endian version 1 */
    ELF_EMACHINE = -4,   /* not AArch64 */
    ELF_ETYPE = -5,      /* not a static executable (ET_EXEC) or static PIE (ET_DYN) */
    ELF_EPHDR = -6,      /* program header table malformed */
    ELF_ESEG = -7,       /* a segment out of the file or the user range */
    ELF_EWX = -8,        /* a segment both writable and executable */
    ELF_EOVERLAP = -9,   /* two segments share a page */
    ELF_EENTRY = -10,    /* entry point not in an executable segment */
    ELF_ENOTE = -11,     /* malformed or conflicting C2O note */
    ELF_EDYN = -12,      /* asks for an interpreter or dynamic linking */
    ELF_ENOSEG = -13,    /* no loadable segment, or too many */
    ELF_ERELOC = -14,    /* a relocation table or entry the kernel can't apply */
};

#define ELF_MAX_PHDRS 128

/* Apply a static PIE's relocations for the image at slide: write64(ctx,
 * va, value) for each, va already slid. With write64 0 it only checks
 * them (elf_load does). ELF_OK, ELF_ERELOC, or the first non-0 write64
 * result. An ET_EXEC file has none. */
int elf_relocate(const void *file, size_t len, const struct exec_image *img, uint64_t slide,
                 int (*write64)(void *ctx, uint64_t va, uint64_t value), void *ctx);

int elf_probe(const void *head, size_t len);
int elf_load(const void *file, size_t len, struct exec_image *img);
extern const struct binfmt elf_binfmt;
#endif
