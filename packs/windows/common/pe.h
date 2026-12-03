/* PE32+ images for ARM64 (Windows' executable and DLL format). A pure
 * parser shared by the Windows Support pack's kernel module (which maps
 * images) and our ntdll (which links them): no allocation, no library
 * calls, every field read with explicit little-endian loads at checked
 * offsets, so no input can make it read or write outside the buffers it is
 * given. Our own code, written from Microsoft's "PE Format" page
 * (learn.microsoft.com/windows/win32/debug/pe-format, read 2026-12-01) and,
 * for .pdata, "ARM64 exception handling"
 * (learn.microsoft.com/cpp/build/arm64-exception-handling). See
 * docs/modules/pe.md and docs/decisions/007-pe-parser-and-test-kit.md.
 *
 * Two views of an image:
 * - the FILE (what is on disk): pe_probe() and pe_parse() read it;
 * - the IMAGE VIEW (the file mapped at its RVAs: SizeOfImage bytes,
 *   headers at 0, each section's raw data at its VirtualAddress, the rest
 *   zero). pe_map() builds one; the kernel builds the same thing page by
 *   page. Everything after mapping (relocations, imports, exports, TLS,
 *   .pdata) works on an image view of exactly img->size_of_image bytes.
 *
 * Rules for callers:
 * - Every output struct is all zero unless the call returned PE_OK. Pass
 *   the walkers only structs a PE_OK call made from the same view; they
 *   re-check every table read against the view anyway, so a wrong struct
 *   gives an error, never a read outside the view.
 * - Walkers are constant time per call: walk idx = 0, 1, ... and stop at
 *   the first PE_END (an idx past it reads whatever follows, still inside
 *   the view).
 * - Names and forwarders point into the view. If the view can change under
 *   you (a mapping the program can write), copy a string before checking
 *   and using it. Following a forwarder is the caller's job; bound the
 *   chain (a -> b -> a).
 * - struct pe_image is about 3.6 KiB: keep it off the kernel stack. */
#ifndef C2O_PE_H
#define C2O_PE_H
#include <stddef.h>
#include <stdint.h>

enum {
    PE_OK = 0,
    PE_END = 1,           /* walkers: no entry at this index (the table ended) */
    PE_ESHORT = -1,       /* the file is shorter than a header it needs */
    PE_EMAGIC = -2,       /* no "MZ", a bad e_lfanew, or no "PE\0\0" */
    PE_EMACHINE = -3,     /* not ARM64 (0xAA64) */
    PE_ECLASS = -4,       /* not a PE32+ image (magic 0x20B, executable flag) */
    PE_EHEADER = -5,      /* inconsistent optional header (sizes, alignment) */
    PE_ESECTION = -6,     /* a section out of order, out of the image or the file */
    PE_EWX = -7,          /* a section both writable and executable */
    PE_EENTRY = -8,       /* entry point missing or not in an executable section */
    PE_EDIR = -9,         /* a data directory outside the image */
    PE_ERELOC = -10,      /* malformed relocation block or unsupported type */
    PE_EIMPORT = -11,     /* malformed import or delay-load table */
    PE_EEXPORT = -12,     /* malformed export table */
    PE_ETLS = -13,        /* malformed TLS directory */
    PE_EPDATA = -14,      /* malformed .pdata */
    PE_ESTRING = -15,     /* a name not NUL-terminated inside the image, or too long */
    PE_ENOTFOUND = -16,   /* lookups: no such export or function */
    PE_EVIEW = -17,       /* the caller's buffer is not the image's size */
};

#define PE_MACHINE_ARM64 0xAA64
#define PE_MAX_SECTIONS 96                 /* the Windows loader's own limit */
#define PE_IMAGE_MAX 0x40000000u           /* 1 GiB: our cap on SizeOfImage */
#define PE_LFANEW_MAX 0x10000u             /* our cap on the PE header's file offset */
#define PE_NAME_MAX 4096                   /* longest name we accept, NUL included */
#define PE_PAGE 0x1000u                    /* ARM64 Windows page size */

/* Section flags (IMAGE_SCN_*) and the protections we derive from them. */
#define PE_SCN_MEM_EXECUTE 0x20000000u
#define PE_SCN_MEM_READ    0x40000000u
#define PE_SCN_MEM_WRITE   0x80000000u
#define PE_PROT_R 1
#define PE_PROT_W 2
#define PE_PROT_X 4

/* COFF Characteristics and DllCharacteristics bits we use. */
#define PE_FILE_RELOCS_STRIPPED 0x0001
#define PE_FILE_EXECUTABLE 0x0002
#define PE_FILE_DLL        0x2000
#define PE_DLLCHAR_DYNAMIC_BASE 0x0040

/* Data directory indexes. */
enum {
    PE_DIR_EXPORT = 0, PE_DIR_IMPORT = 1, PE_DIR_RESOURCE = 2, PE_DIR_EXCEPTION = 3,
    PE_DIR_SECURITY = 4, PE_DIR_BASERELOC = 5, PE_DIR_DEBUG = 6, PE_DIR_TLS = 9,
    PE_DIR_LOAD_CONFIG = 10, PE_DIR_IAT = 12, PE_DIR_DELAY_IMPORT = 13, PE_DIR_COUNT = 16,
};

struct pe_section {
    char name[9];                 /* NUL-terminated copy of the 8-byte name */
    uint32_t rva, vsize;          /* vsize: the size in memory (never 0 here) */
    uint32_t raw_off, raw_size;   /* bytes copied from the file: raw_size (<= vsize) */
    uint32_t flags;               /* IMAGE_SCN_* */
    uint8_t prot;                 /* PE_PROT_* */
};

struct pe_dir { uint32_t rva, size; };

struct pe_image {
    uint16_t machine, characteristics, subsystem, dll_characteristics;
    uint64_t image_base;          /* preferred base, a multiple of 64 KiB */
    uint32_t entry_rva;           /* 0 only for a DLL without an entry point */
    uint32_t size_of_image, size_of_headers;
    uint32_t section_align, file_align;
    uint64_t stack_reserve, stack_commit, heap_reserve, heap_commit;
    unsigned nsections;
    struct pe_section sec[PE_MAX_SECTIONS];
    struct pe_dir dir[PE_DIR_COUNT];   /* absent directories are {0, 0} */
};

/* 1 if the first len bytes (only the first 64 are looked at) can start a
 * PE image: "MZ" and a plausible e_lfanew. The PE header itself may lie
 * beyond the binfmt probe window, so everything else is pe_parse()'s job. */
int pe_probe(const void *head, size_t len);

/* Read and check the headers and section table of the file. On PE_OK, img
 * describes an image that pe_map() can lay out: sections ascending, not
 * overlapping, page-aligned, inside SizeOfImage, their raw data inside the
 * file, none both writable and executable; every directory inside the
 * image (the certificate table, a file range, inside the file). A stack
 * or heap commit larger than its reserve is clamped to the reserve. */
int pe_parse(const void *file, size_t len, struct pe_image *img);

/* pe_parse() for an image that is already mapped: view holds at least its
 * headers (view_len bytes readable, which must cover SizeOfHeaders). The
 * same rules, except that section data is at its RVA, so raw_off = rva and
 * raw_size = vsize, and the file offsets in the section table are ignored. */
int pe_parse_view(const void *view, size_t view_len, struct pe_image *img);

/* pe_parse() with only the start of the file in hand: head holds its first
 * head_len bytes, file_len is the whole length. The headers (SizeOfHeaders)
 * must lie inside head; section data is only checked against file_len (the
 * caller reads it from the file later). The kernel uses this to map an
 * image without reading the file whole. */
int pe_parse_head(const void *head, size_t head_len, uint64_t file_len, struct pe_image *img);

/* 1 if the image may be placed elsewhere than its ImageBase: not
 * IMAGE_FILE_RELOCS_STRIPPED, and either it has base relocations or it says
 * DYNAMIC_BASE with none (then there is nothing to fix). An image whose
 * relocation directory is empty and which doesn't say DYNAMIC_BASE runs at
 * its own base or not at all. */
int pe_movable(const struct pe_image *img);

/* Lay the file out as an image view in view[0, view_len), which must be
 * exactly img->size_of_image bytes: headers, sections, zero elsewhere.
 * Every copy is re-checked against len and view_len first (the image need
 * not be trusted); on an error nothing is written. */
int pe_map(const void *file, size_t len, const struct pe_image *img, void *view, size_t view_len);

/* Base relocations: add new_base - img->image_base to every DIR64 field.
 * new_base must be 64 KiB-aligned; an image with no relocations moves as
 * it is unless IMAGE_FILE_RELOCS_STRIPPED says it can't. The whole table is
 * checked first (even when nothing moves), and a relocation may not target
 * the relocation table itself; on an error the view is unchanged. */
int pe_relocate(void *view, size_t view_len, const struct pe_image *img, uint64_t new_base);

/* Base relocations one field at a time, from a copy of the relocation
 * table (exactly img->dir[PE_DIR_BASERELOC].size bytes) instead of a whole
 * view: begin checks the whole table by pe_relocate's rules (fields inside
 * the image, none in the table itself, DIR64 and ABSOLUTE only); next gives
 * the RVA of each DIR64 field in table order (add the slide to its 8 bytes),
 * then PE_END. The table must not change between begin and the last next. */
struct pe_reloc_iter {
    const uint8_t *table;
    uint32_t len, block, at;
};
int pe_reloc_begin(const void *table, size_t len, const struct pe_image *img, struct pe_reloc_iter *it);
int pe_reloc_next(struct pe_reloc_iter *it, uint32_t *rva);

/* Imports. Walk DLLs with idx = 0, 1, ... until PE_END; then each DLL's
 * symbols the same way. Names point into the view. */
struct pe_import_dll {
    const char *name;
    uint32_t lookup_rva;          /* import lookup table (or the IAT if it is 0) */
    uint32_t iat_rva;             /* where the resolved addresses go */
    int delay;                    /* 1 for a delay-load descriptor */
    uint32_t handle_rva;          /* delay-load only: the module handle slot */
};
struct pe_import_sym {
    const char *name;             /* NULL when imported by ordinal */
    uint16_t hint;                /* by name: the hint; by ordinal: the ordinal */
    uint32_t iat_slot_rva;        /* the 8-byte slot to fill */
};
int pe_import_dll(const void *view, size_t view_len, const struct pe_image *img, unsigned idx,
                  struct pe_import_dll *out);
int pe_delay_dll(const void *view, size_t view_len, const struct pe_image *img, unsigned idx,
                 struct pe_import_dll *out);
int pe_import_sym(const void *view, size_t view_len, const struct pe_import_dll *dll, unsigned idx,
                  struct pe_import_sym *out);

/* Exports. */
struct pe_exports {
    const char *dll_name;         /* may be NULL if the table names none */
    uint32_t ordinal_base, nfuncs, nnames;
    uint32_t funcs_rva, names_rva, ordinals_rva;
    uint32_t dir_rva, dir_size;   /* an address inside this range is a forwarder */
};
struct pe_export {
    uint32_t rva;                 /* the symbol, when forwarder is NULL */
    const char *forwarder;        /* "DLL.name" or "DLL.#ord", else NULL */
    uint32_t ordinal;             /* biased (what importers use) */
    const char *name;             /* set by pe_export_name(), else NULL */
};
int pe_exports(const void *view, size_t view_len, const struct pe_image *img, struct pe_exports *out);
int pe_export_by_ordinal(const void *view, size_t view_len, const struct pe_exports *ex,
                         uint32_t ordinal, struct pe_export *out);
int pe_export_by_name(const void *view, size_t view_len, const struct pe_exports *ex,
                      const char *name, uint16_t hint, struct pe_export *out);
/* The idx-th named export, in name-table order. */
int pe_export_name(const void *view, size_t view_len, const struct pe_exports *ex, unsigned idx,
                   struct pe_export *out);

/* TLS. Addresses are VAs for an image loaded at base (after relocation).
 * start = end = 0 means no template (a directory with only callbacks). */
struct pe_tls {
    uint32_t start_rva, end_rva;  /* the template's initialised bytes */
    uint32_t zero_fill;
    uint32_t index_rva;           /* where the loader stores the module's TLS index */
    uint32_t callbacks_rva;       /* the NULL-terminated callback array, or 0 */
    uint32_t align;               /* the block's alignment in bytes (Characteristics), 0 if unstated */
};
int pe_tls(const void *view, size_t view_len, const struct pe_image *img, uint64_t base,
           struct pe_tls *out);
/* The idx-th callback's RVA, PE_END after the last. */
int pe_tls_callback(const void *view, size_t view_len, const struct pe_image *img, uint64_t base,
                    const struct pe_tls *tls, unsigned idx, uint32_t *rva);

/* .pdata (ARM64): the function containing rva, from the sorted 8-byte
 * entries. For a link record (flag 3, a jump island) the parent is
 * returned; a link record carries no length, so any rva from the island up
 * to the next entry resolves to that parent. */
struct pe_function {
    uint32_t begin_rva, length;   /* length in bytes */
    uint32_t unwind;              /* the second word: packed data or .xdata RVA */
    uint8_t flag;                 /* 0 .xdata, 1 packed, 2 packed fragment */
};
int pe_pdata_count(const struct pe_image *img, unsigned *count);
int pe_pdata_entry(const void *view, size_t view_len, const struct pe_image *img, unsigned idx,
                   struct pe_function *out);
int pe_pdata_find(const void *view, size_t view_len, const struct pe_image *img, uint32_t rva,
                  struct pe_function *out);
#endif
